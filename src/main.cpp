// ==================== 头文件 ====================
#include <math.h>
#include <Arduino.h>
#include <driver/adc.h>
#include <soc/adc_channel.h>

// BLE
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// TensorFlow Lite Micro
#include <tensorflow/lite/micro/micro_mutable_op_resolver.h>
#include <tensorflow/lite/micro/micro_interpreter.h>
#include <tensorflow/lite/micro/micro_op_resolver.h>
#include <tensorflow/lite/schema/schema_generated.h>

#include "ecg_model.h"
#include "ecg_processor.h"
#include "protocol.h"

// 模型变量名兼容处理
#ifndef g_ecg_model_data
#define g_ecg_model_data ecg_model_tflite
#endif

// BLE服务和特征定义
#define SERVICE_UUID           "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define HRV_CHARACTERISTIC_UUID   "beb5483e-36e1-4688-b7f5-ea07361b26a8"  // HRV数据特征值
#define WAVEFORM_CHARACTERISTIC_UUID "a8b9c7d4-5e6f-7a8b-9c0d-e1f2a3b4c5d6"  // 波形数据特征值
#define STATUS_CHARACTERISTIC_UUID   "c6d7e8f9-a0b1-c2d3-e4f5-a6b7c8d9e0f1"  // 状态数据特征值

BLEServer* pServer = NULL;
BLECharacteristic* pHRVCharacteristic = NULL;        // HRV数据特征值
BLECharacteristic* pWaveformCharacteristic = NULL;   // 波形数据特征值
BLECharacteristic* pStatusCharacteristic = NULL;     // 状态数据特征值
bool deviceConnected = false;
bool oldDeviceConnected = false;

// Binary protocol sequence counters
uint8_t waveSeq = 0, hrvSeq = 0, statusSeq = 0;

// Last-sent state trackers for event-driven messages
uint8_t lastSentFlags = 0xFF;
int16_t lastSentBaselineX10 = -1;
uint8_t lastSentFusionAlert = 0xFF;
uint8_t lastSentFusionState = 0xFF;
uint8_t lastSentAIAlert = 0xFF;
uint8_t lastSentAIResultCode = 0xFF;
uint8_t lastSentHRVAlert = 0xFF;
uint8_t lastSentHRVResultCode = 0xFF;
uint8_t lastSentRecCode = 0xFF;
bool    lastSentLeadOff = false;

// ==================== HRV 指标（由 ecg_processor 计算并同步）====================
float _bpm;    // 心率 (beats per minute)
float _ibi;    // 心跳间隔 (ms)
float _sdnn;   // RR间期标准差 — 反映总体心率变异性
float _sdsd;   // 相邻RR间期差值的标准差
float _rmssd;  // 相邻RR间期差值平方和的均方根
float _pnn20;  // 相邻RR间期差 >20ms 的百分比
float _pnn50;  // 相邻RR间期差 >50ms 的百分比

// ==================== ECG 采样 & 缓冲区 ====================
const int SAMPLE_RATE = 100;  // 100Hz，与模型训练频率一致
int16_t ecgBuffer[BUFFER_SIZE];  // 环形缓冲区，供 BLE 波形传输和 AI 推理共用
int bufferIndex = 0;

// ==================== TensorFlow Lite Micro ====================
bool aiModelLoaded = false;
float heartHealthRisk = 0.0;  // AI输出的综合风险值（取 MI/HYP 最大概率）
float aiClassProbs[5] = {0};  // 反量化后的5类概率 [NORM,MI,STTC,CD,HYP]
tflite::MicroMutableOpResolver<16> resolver;  // 注册最多16个op，为模型扩展留余量
const tflite::Model* model = nullptr;
tflite::MicroInterpreter* interpreter = nullptr;
TfLiteTensor* input_tensor = nullptr;
TfLiteTensor* output_tensor = nullptr;
constexpr int kTensorArenaSize = 128 * 1024; // 增加到128KB以确保足够的空间
static uint8_t* tensor_arena = nullptr;  // 改为指针，在initializeAIModel中动态分配PSRAM

// TFLite ErrorReporter（必须非空）
class SimpleErrorReporter : public tflite::ErrorReporter {
public:
  int Report(const char* format, va_list args) override {
    // 将错误信息输出到串口
    char buffer[256];
    vsnprintf(buffer, sizeof(buffer), format, args);
    Serial.print("[TFLite Error] ");
    Serial.println(buffer);
    return 0;
  }
};
static SimpleErrorReporter error_reporter;

// LED和蜂鸣器状态控制
unsigned long redLedLastBlink = 0;
unsigned long blueLedLastBlink = 0;
unsigned long buzzerLastBeep = 0;
bool redLedState = false;
bool blueLedState = false;
bool buzzerState = false;
bool leadOffDetected = false; // 导联脱落检测标志

// ECG信号质量检测
unsigned long lastValidBeat = 0;
const unsigned long LEAD_OFF_TIMEOUT = 5000; // 5秒内无有效心跳认为导联脱落

// 导联脱落去抖（防止瞬间接触不良导致频繁告警）
unsigned long leadOffStartTime = 0;     // 导联脱落开始时间
const unsigned long LEAD_OFF_DEBOUNCE = 3000; // 持续3秒以上才判定脱落
bool leadOffConfirmed = false;          // 确认的脱落状态

// ==================== 双算法融合系统新增数据结构 ====================

// AI预测结果结构
struct AIPrediction {
    float norm_prob;   // NORM概率 (正常心电图)
    float mi_prob;     // MI概率 (心肌梗死)
    float sttc_prob;   // STTC概率 (ST-T改变)
    float cd_prob;     // CD概率 (传导障碍)
    float hyp_prob;    // HYP概率 (心肌肥厚)
    int alert_level;   // 警报级别: 0=正常, 1=黄色, 2=红色
    String description; // 描述文本
    uint8_t result_code; // AIResultCode enum value
};

// HRV预警结果结构
struct HRVAlert {
    float sdnn_current;      // 当前SDNN值
    float sdnn_baseline;     // 当前基线值
    float mutation_ratio;    // 突变幅度(%)
    int alert_level;         // 警报级别: 0=正常, 1=黄色, 2=红色
    String recommendation;   // 建议文本
    unsigned long condition_start_time; // 条件开始时间（用于持续时间判断）
    uint8_t result_code;     // HRVResultCode enum value
    uint8_t rec_code;        // RecCode enum value
};

// 融合决策结果
struct FusionResult {
    int final_alert_level;   // 最终警报级别: 0=正常, 1=黄色, 2=红色
    String recommendation;   // 综合建议
    bool is_rest_state;      // 是否静息状态
    String ai_result;        // AI结果描述
    String hrv_result;       // HRV结果描述
    uint8_t rec_code;        // RecCode enum value
};

// ==================== 双算法融合系统全局变量 ====================

// AI相关
AIPrediction currentAI;           // 当前AI预测结果
bool aiPredictionValid = false;   // AI预测是否有效

// HRV基线管理
float hrv_baseline_sdnn = 0.0;    // HRV基线SDNN值
unsigned long baseline_init_start = 0;  // 基线初始化开始时间
bool baseline_initialized = false;      // 基线是否已初始化
unsigned long last_baseline_update = 0; // 上次基线更新时间
const unsigned long BASELINE_INIT_DURATION = 180000;  // 基线初始化时长: 3分钟(毫秒)
const unsigned long BASELINE_UPDATE_INTERVAL = 60000; // 基线更新间隔: 1分钟(毫秒)

// HRV预警状态跟踪
HRVAlert currentHRV;                           // 当前HRV预警结果
const float MUTATION_THRESHOLD_YELLOW = 40.0;  // 黄色预警阈值: 40%
const float MUTATION_THRESHOLD_RED = 70.0;     // 红色预警阈值: 70%
const unsigned long YELLOW_DURATION_REQUIRED = 60000;  // 黄色预警需要持续60秒
const unsigned long RED_DURATION_REQUIRED = 30000;     // 红色预警需要持续30秒
const float SDNN_ABSOLUTE_MIN = 25.0;  // SDNN绝对最小值(立即红色预警)

// 心率状态判断
const float HEART_RATE_REST_THRESHOLD = 90.0;  // 静息/运动心率阈值: 90 BPM

// 融合决策结果
FusionResult currentFusion;        // 当前融合决策结果

// LED和蜂鸣器控制增强
unsigned long lastAlertUpdate = 0;  // 上次警报更新时间
const unsigned long ALERT_UPDATE_INTERVAL = 1000;  // 警报更新间隔: 1秒

// -------------------- 函数声明（仅保留main.cpp特有的）--------------------
void sendHRVMetrics();
void sendWaveformData();
void sendStatusEvent();
void sendFusionEvent();
void handleLeadOff();
bool initializeAIModel();
void runAIInferenceIfNeeded();

// ==================== 双算法融合系统新增函数声明 ====================
AIPrediction analyzeAIPrediction();
HRVAlert analyzeHRVAlert();
FusionResult fuseDecisions(AIPrediction ai, HRVAlert hrv);
void updateBaseline(float current_sdnn);
bool isRestState(float bpm);
void updateAlertIndicators(FusionResult result);
void initBaselineSystem();


// ==================== BLE 连接回调 ====================
class MyServerCallbacks: public BLEServerCallbacks {
    void onConnect(BLEServer* pServer) {
      deviceConnected = true;
      // 重置 lastSent 跟踪变量，确保新连接设备立即收到完整状态快照
      lastSentFlags = 0xFF;
      lastSentBaselineX10 = -1;
      lastSentFusionAlert = 0xFF;
      lastSentFusionState = 0xFF;
      lastSentAIAlert = 0xFF;
      lastSentAIResultCode = 0xFF;
      lastSentHRVAlert = 0xFF;
      lastSentHRVResultCode = 0xFF;
      lastSentRecCode = 0xFF;
      lastSentLeadOff = false;
      Serial.println("Device connected");
    };

    void onDisconnect(BLEServer* pServer) {
      deviceConnected = false;
      Serial.println("Device disconnected");
      delay(500);
      pServer->startAdvertising(); // restart advertising
      Serial.println("Restarted advertising");
    }
};

// ==================== BLE 数据发送 (Binary Protocol v2) ====================

// 通过BLE发送HRV指标（二进制格式，1Hz）
void sendHRVMetrics() {
  if (!deviceConnected || !pHRVCharacteristic) return;

  HRVMetricsPayload p;
  p.bpm_x10     = clampU16(static_cast<int32_t>(_bpm * 10.0f));
  p.ibi         = clampU16(static_cast<int32_t>(_ibi));
  p.sdnn_x10    = clampU16(static_cast<int32_t>(_sdnn * 10.0f));
  p.sdsd_x10    = clampU16(static_cast<int32_t>(_sdsd * 10.0f));
  p.rmssd_x10   = clampU16(static_cast<int32_t>(_rmssd * 10.0f));
  p.pnn20_x100  = clampU8 (static_cast<int32_t>(_pnn20 * 100.0f));
  p.pnn50_x100  = clampU8 (static_cast<int32_t>(_pnn50 * 100.0f));
  p.risk_x100   = clampU8 (static_cast<int32_t>(heartHealthRisk * 100.0f));
  p.mutation_x2 = clampU8(static_cast<int32_t>(currentHRV.mutation_ratio * 2.0f));

  uint8_t buf[32];
  size_t len = buildPacket(buf, PktType::HRV_METRICS, hrvSeq++, &p, sizeof(p));

  pHRVCharacteristic->setValue(buf, len);
  pHRVCharacteristic->notify();

  // BLE 发送确认已关闭，见健康报告
}

// 通过BLE发送ECG波形数据（二进制格式，10Hz，仅发送最新采样点）
void sendWaveformData() {
  if (!deviceConnected || !pWaveformCharacteristic) return;

  static int lastSendIdx = -1;
  if (lastSendIdx < 0) lastSendIdx = bufferIndex;

  // 计算自上次发送以来新增的采样点数量
  int newCount = (bufferIndex - lastSendIdx + BUFFER_SIZE) % BUFFER_SIZE;
  if (newCount > 10) newCount = 10;  // 每次最多10个点（100ms窗口）
  if (newCount <= 0) return;

  uint8_t buf[64];
  buf[4] = static_cast<uint8_t>(newCount);  // payload[0] = count
  size_t payloadPos = 5;
  for (int i = 0; i < newCount; i++) {
    int idx = (lastSendIdx + i) % BUFFER_SIZE;
    int16_t val = ecgBuffer[idx];
    buf[payloadPos++] = val & 0xFF;
    buf[payloadPos++] = (val >> 8) & 0xFF;
  }

  size_t payloadLen = 1 + newCount * 2;
  size_t totalLen = buildPacket(buf, PktType::WAVE, waveSeq++, buf + 4, payloadLen);

  pWaveformCharacteristic->setValue(buf, totalLen);
  pWaveformCharacteristic->notify();

  lastSendIdx = (lastSendIdx + newCount) % BUFFER_SIZE;

  // BLE 发送确认已关闭，见健康报告
}

// 通过BLE发送设备状态（二进制格式，事件驱动）
void sendStatusEvent() {
  if (!deviceConnected || !pStatusCharacteristic) return;

  uint8_t flags = buildStatusFlags(readyFlag, leadOffDetected,
                                    currentFusion.is_rest_state);
  int16_t baseline_x10 = clampI16(static_cast<int32_t>(hrv_baseline_sdnn * 10.0f));

  // 仅在状态变化时发送
  if (flags == lastSentFlags &&
      abs(static_cast<int>(baseline_x10) - static_cast<int>(lastSentBaselineX10)) < 2) {
    return;
  }

  StatusEventPayload p;
  p.flags = flags;
  p.baseline_sdnn_x10 = static_cast<uint16_t>(baseline_x10);

  uint8_t buf[16];
  size_t len = buildPacket(buf, PktType::STATUS_EVENT, statusSeq++, &p, sizeof(p));

  pStatusCharacteristic->setValue(buf, len);
  pStatusCharacteristic->notify();

  lastSentFlags = flags;
  lastSentBaselineX10 = baseline_x10;

  // BLE 事件已关闭，见健康报告
}

// 通过BLE发送融合决策结果（二进制格式，事件驱动）
void sendFusionEvent() {
  if (!deviceConnected || !pStatusCharacteristic) return;

  uint8_t alert    = static_cast<uint8_t>(currentFusion.final_alert_level);
  uint8_t state    = currentFusion.is_rest_state ? 0 : 1;
  uint8_t aiAlert  = static_cast<uint8_t>(currentAI.alert_level);
  uint8_t aiCode   = currentAI.result_code;
  uint8_t hrvAlert = static_cast<uint8_t>(currentHRV.alert_level);
  uint8_t hrvCode  = currentHRV.result_code;
  uint8_t rec      = currentFusion.rec_code;

  // 仅在关键字段变化时发送
  if (alert == lastSentFusionAlert &&
      state == lastSentFusionState &&
      aiAlert == lastSentAIAlert &&
      aiCode == lastSentAIResultCode &&
      hrvAlert == lastSentHRVAlert &&
      hrvCode == lastSentHRVResultCode &&
      rec == lastSentRecCode) {
    return;
  }

  FusionEventPayload p;
  p.alert_level     = alert;
  p.state           = state;
  p.ai_alert_level  = aiAlert;
  p.ai_result_code  = aiCode;
  p.hrv_alert_level = hrvAlert;
  p.hrv_result_code = hrvCode;
  p.rec_code        = rec;

  uint8_t buf[16];
  size_t len = buildPacket(buf, PktType::FUSION_EVENT, statusSeq++, &p, sizeof(p));

  pStatusCharacteristic->setValue(buf, len);
  pStatusCharacteristic->notify();

  lastSentFusionAlert  = alert;
  lastSentFusionState  = state;
  lastSentAIAlert      = aiAlert;
  lastSentAIResultCode = aiCode;
  lastSentHRVAlert     = hrvAlert;
  lastSentHRVResultCode = hrvCode;
  lastSentRecCode      = rec;

  // BLE 事件已关闭，见健康报告
}

// 导联脱落处理
void handleLeadOff() {
  // 蓝灯快速闪烁（提示用户检查电极）
  static unsigned long leadOffLastBlink = 0;
  const unsigned long LEAD_OFF_BLINK_INTERVAL = 500;  // 0.5秒闪烁一次
  
  if (millis() - leadOffLastBlink > LEAD_OFF_BLINK_INTERVAL) {
    blueLedState = !blueLedState;
    digitalWrite(BLUE_LED, blueLedState ? LOW : HIGH);  // 共阳极：LOW=亮
    leadOffLastBlink = millis();
  }
  
  // 蜂鸣器慢节奏"嘀...嘀..."声（每1.5秒响0.2秒）
  static unsigned long buzzerCycleStart = 0;
  const unsigned long BUZZER_CYCLE = 1500;  // 1.5秒周期
  const unsigned long BUZZER_ON_TIME = 200; // 响0.2秒
  
  unsigned long cycleTime = millis() - buzzerCycleStart;
  if (cycleTime > BUZZER_CYCLE) {
    buzzerCycleStart = millis();
    cycleTime = 0;
  }
  
  if (cycleTime < BUZZER_ON_TIME) {
    digitalWrite(BUZZER_PIN, HIGH);
  } else {
    digitalWrite(BUZZER_PIN, LOW);
  }
  
  digitalWrite(RED_LED, HIGH); // 红灯关闭（共阳极：HIGH=熄）

  // 仅在导联脱落状态变化时发送一次事件（避免消息风暴）
  if (deviceConnected && pStatusCharacteristic && !lastSentLeadOff) {
    uint8_t flags = buildStatusFlags(false, true, true);  // NOT_READY, LEAD_OFF, REST
    StatusEventPayload p;
    p.flags = flags;
    p.baseline_sdnn_x10 = 0;

    uint8_t buf[16];
    size_t len = buildPacket(buf, PktType::STATUS_EVENT, statusSeq++, &p, sizeof(p));
    pStatusCharacteristic->setValue(buf, len);
    pStatusCharacteristic->notify();
    lastSentLeadOff = true;
    lastSentFlags = 0xFF;  // 强制下次正常状态时发送

    // 导联脱落事件，无需打印
  }
}

// ==================== AI 模型初始化与推理 ====================

// 加载 TFLite 模型，从 PSRAM 分配 tensor arena，注册所需 op
bool initializeAIModel() {
  Serial.println("Initializing AI model...");
  
  // 从 PSRAM 动态分配 tensor_arena（16字节对齐）
  if (tensor_arena == nullptr) {
    tensor_arena = (uint8_t*)heap_caps_malloc(kTensorArenaSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (tensor_arena == nullptr) {
      Serial.println("❌ ERROR: Failed to allocate tensor_arena in PSRAM!");
      Serial.printf("   Free PSRAM: %d bytes\n", ESP.getFreePsram());
      Serial.printf("   Required: %d bytes\n", kTensorArenaSize);
      return false;
    }
    Serial.printf("✅ Tensor Arena allocated in PSRAM: %d KB at 0x%X\n", 
                  kTensorArenaSize / 1024, (uint32_t)tensor_arena);
  } else {
    Serial.printf("⚠️ Tensor Arena already allocated at 0x%X\n", (uint32_t)tensor_arena);
  }
  
  // 解析模型
  model = tflite::GetModel(g_ecg_model_data);
  if (model->version() != TFLITE_SCHEMA_VERSION) {
    Serial.println("Model version mismatch");
    return false;
  }

  // 解析操作 - 根据模型实际需要添加支持的操作符
  resolver.AddFullyConnected();
  resolver.AddRelu();
  resolver.AddSoftmax();
  resolver.AddReshape();
  resolver.AddConcatenation();
  resolver.AddAdd();
  resolver.AddMul();
  resolver.AddSub();
  // resolver.AddDiv();  // TFLite Micro 不支持 AddDiv，注释掉
  resolver.AddMaximum();
  resolver.AddMinimum();
  resolver.AddExpandDims();  // 添加 EXPAND_DIMS 操作符支持
  resolver.AddConv2D();      // 添加 CONV_2D 卷积操作符支持
  resolver.AddMean();        // 添加 MEAN 均值操作符支持

  // 验证 tensor_arena 已正确分配
  if (tensor_arena == nullptr) {
    Serial.println("❌ ERROR: tensor_arena is NULL before creating interpreter!");
    return false;
  }
  Serial.printf("Creating interpreter with arena at 0x%X, size %d bytes\n", 
                (uint32_t)tensor_arena, kTensorArenaSize);
  
  // 动态创建解释器（不使用 static，避免过早构造）
  // 注意：error_reporter 必须非空！
  interpreter = new tflite::MicroInterpreter(
    model, 
    resolver, 
    tensor_arena, 
    kTensorArenaSize,
    &error_reporter,  // 使用自定义错误报告器（不能为nullptr）
    nullptr,  // resource_variables
    nullptr   // profiler
  );
  
  if (interpreter == nullptr) {
    Serial.println("❌ ERROR: Failed to create MicroInterpreter!");
    return false;
  }
  Serial.println("✅ MicroInterpreter created successfully");

  // 分配张量
  TfLiteStatus allocate_status = interpreter->AllocateTensors();
  if (allocate_status != kTfLiteOk) {
    Serial.println("AllocateTensors() failed");
    return false;
  }

  // 获取输入和输出张量
  input_tensor = interpreter->input(0);
  output_tensor = interpreter->output(0);

  // 打印模型详细信息（使用维度信息而非字节数计算）
  Serial.println("--- AI Model Input Details ---");
  Serial.printf("Input dims count: %d\n", input_tensor->dims->size);
  
  int total_elements = 1;
  for (int i = 0; i < input_tensor->dims->size; i++) {
    Serial.printf("  Dim[%d]: %d\n", i, input_tensor->dims->data[i]);
    if (i > 0) { // 跳过 batch 维度
      total_elements *= input_tensor->dims->data[i];
    }
  }
  Serial.printf("Total input elements (excluding batch): %d\n", total_elements);
  Serial.printf("Tensor data type: %d (0=Float32, 9=Int8)\n", input_tensor->type);
  
  Serial.println("--- AI Model Output Details ---");
  Serial.printf("Output dims count: %d\n", output_tensor->dims->size);
  for (int i = 0; i < output_tensor->dims->size; i++) {
    Serial.printf("  Dim[%d]: %d\n", i, output_tensor->dims->data[i]);
  }
  Serial.printf("Output bytes: %d\n", output_tensor->bytes);
  Serial.println("------------------------------");

  Serial.println("AI model loaded successfully");
  aiModelLoaded = true;
  return true;
}

// 每10秒从环形缓冲区取1000个采样点，经过去均值+归一化后量化送入INT8模型推理
void runAIInferenceIfNeeded() {
  if (!aiModelLoaded) return;
  if (!readyFlag) return;  // HRV 未就绪时跳过 AI 推理（数据无意义）

  static unsigned long lastInference = 0;
  const unsigned long INFERENCE_INTERVAL = 10000;

  if (millis() - lastInference > INFERENCE_INTERVAL) {
    Serial.println("Running AI inference...");

    // 1. 从环形缓冲区复制最近1000个采样点
    float rawSignal[1000];
    for (int i = 0; i < 1000; i++) {
      int idx = (bufferIndex - 1000 + i + BUFFER_SIZE) % BUFFER_SIZE;
      rawSignal[i] = (float)ecgBuffer[idx];
    }

    // 2. 预处理：去均值 + 标准差归一化
    float mean = 0.0;
    for (int i = 0; i < 1000; i++) mean += rawSignal[i];
    mean /= 1000.0;

    float variance = 0.0;
    for (int i = 0; i < 1000; i++) {
      float centered = rawSignal[i] - mean;
      variance += centered * centered;
    }
    variance /= 1000.0;
    float std_dev = sqrt(variance);

    for (int i = 0; i < 1000; i++) {
      rawSignal[i] = (rawSignal[i] - mean) / (std_dev > 0.001f ? std_dev : 1.0f);
    }

    // 3. 量化 float → int8（使用模型输入张量的量化参数）
    float input_scale = input_tensor->params.scale;
    int32_t input_zero_point = input_tensor->params.zero_point;
    Serial.printf("Input quantization: scale=%.6f, zero_point=%d\n", input_scale, input_zero_point);

    for (int i = 0; i < 1000; i++) {
      int32_t q = static_cast<int32_t>(round(rawSignal[i] / input_scale)) + input_zero_point;
      input_tensor->data.int8[i] = static_cast<int8_t>(constrain(q, -128, 127));
    }

    // 4. 运行推理
    TfLiteStatus invoke_status = interpreter->Invoke();
    if (invoke_status != kTfLiteOk) {
      Serial.println("Invoke() failed");
      lastInference = millis();
      return;
    }

    // 5. 输出反量化 int8 → float
    int num_outputs = output_tensor->dims->data[1];  // 第二维 = 类别数
    float output_scale = output_tensor->params.scale;
    int32_t output_zero_point = output_tensor->params.zero_point;
    Serial.printf("Output quant: scale=%.6f, zero_point=%d, classes=%d\n",
                  output_scale, output_zero_point, num_outputs);

    if (num_outputs == 5) {
      aiPredictionValid = true;

      // 反量化原始概率
      float rawProbs[5];
      for (int i = 0; i < 5; i++) {
        rawProbs[i] = (output_tensor->data.int8[i] - output_zero_point) * output_scale;
        rawProbs[i] = constrain(rawProbs[i], 0.0f, 1.0f);
      }

      // EMA 平滑: 防止单次推理噪声导致预测跳变
      // α=0.25 → 约 4 次推理(40秒)到达新稳态，抑制瞬态尖峰
      static float emaProbs[5] = {0};
      static bool  emaInit = false;
      const float EMA_ALPHA = 0.25f;
      if (!emaInit) {
        for (int i = 0; i < 5; i++) emaProbs[i] = rawProbs[i];
        emaInit = true;
      } else {
        for (int i = 0; i < 5; i++)
          emaProbs[i] = EMA_ALPHA * rawProbs[i] + (1.0f - EMA_ALPHA) * emaProbs[i];
      }

      Serial.println("=== AI Model Output ===");
      const char* classNames[5] = {"NORM", "MI", "STTC", "CD", "HYP"};
      for (int i = 0; i < 5; i++) {
        aiClassProbs[i] = emaProbs[i];  // 用平滑值替代原始值
        Serial.printf("  %s: raw=%.4f ema=%.4f\n", classNames[i], rawProbs[i], emaProbs[i]);
      }
      Serial.println("=======================");

      heartHealthRisk = max(aiClassProbs[1], aiClassProbs[4]);  // MI 或 HYP 最大概率
    } else {
      aiPredictionValid = false;
      Serial.printf("Warning: Expected 5 classes, got %d\n", num_outputs);

      float max_prob = 0.0;
      for (int i = 0; i < num_outputs; i++) {
        float prob = (output_tensor->data.int8[i] - output_zero_point) * output_scale;
        prob = constrain(prob, 0.0f, 1.0f);
        if (prob > max_prob) max_prob = prob;
      }
      heartHealthRisk = max_prob;
    }

    lastInference = millis();
  }
}
// ==================== 双算法融合系统函数实现 ====================

/**
 * 检查静息/运动状态 — 心率 ≤90 为静息，>90 为运动
 */
bool isRestState(float bpm) {
    return (bpm <= HEART_RATE_REST_THRESHOLD);
}

void initBaselineSystem() {
    baseline_init_start = millis();
    baseline_initialized = false;
    hrv_baseline_sdnn = 0.0;
    last_baseline_update = millis();
    
    Serial.println("HRV Baseline System Initialized. Collecting data for 3 minutes...");
}

/**
 * 更新动态基线
 * @param current_sdnn 当前SDNN值
 * 
 * 规则：
 * 1. 前3分钟：收集数据计算初始基线
 * 2. 之后每1分钟更新一次基线：新基线 = 0.6 × 旧基线 + 0.4 × 最近1分钟平均值
 */
void updateBaseline(float current_sdnn) {
    unsigned long currentTime = millis();
    
    // 阶段1: 初始化基线（前3分钟）
    if (!baseline_initialized) {
        // 简单累加求平均（实际应该用滑动窗口，这里简化处理）
        static float sdnn_sum = 0.0;
        static int sdnn_count = 0;
        
        sdnn_sum += current_sdnn;
        sdnn_count++;
        
        if (currentTime - baseline_init_start >= BASELINE_INIT_DURATION) {
            // 3分钟已到，计算初始基线
            hrv_baseline_sdnn = sdnn_sum / sdnn_count;
            baseline_initialized = true;
            
            Serial.print("Baseline initialized: SDNN = ");
            Serial.print(hrv_baseline_sdnn);
            Serial.println(" ms");
            
            // 重置计数器用于后续更新
            sdnn_sum = 0.0;
            sdnn_count = 0;
            last_baseline_update = currentTime;
        }
        return;
    }
    
    // 阶段2: 动态更新基线（每1分钟）
    static float recent_sdnn_sum = 0.0;
    static int recent_sdnn_count = 0;
    
    recent_sdnn_sum += current_sdnn;
    recent_sdnn_count++;
    
    if (currentTime - last_baseline_update >= BASELINE_UPDATE_INTERVAL) {
        // 计算最近1分钟的平均SDNN
        float recent_avg = recent_sdnn_sum / recent_sdnn_count;
        
        // 平滑更新：新基线 = 0.6 × 旧基线 + 0.4 × 新平均值
        float old_baseline = hrv_baseline_sdnn;
        hrv_baseline_sdnn = 0.6 * old_baseline + 0.4 * recent_avg;
        
        Serial.print("Baseline updated: Old=");
        Serial.print(old_baseline);
        Serial.print(", Recent Avg=");
        Serial.print(recent_avg);
        Serial.print(", New=");
        Serial.println(hrv_baseline_sdnn);
        
        // 重置计数器
        recent_sdnn_sum = 0.0;
        recent_sdnn_count = 0;
        last_baseline_update = currentTime;
    }
}

/**
 * AI预测分析函数（v2: 个人基线校准版）
 *
 * 前 3 分钟收集个人基线，之后用相对偏离判断：
 *   - RED: NORM 下降 >0.25 且 MI+HYP 上升 >0.25
 *   - YELLOW: NORM 下降 >0.15 或 MI+HYP 上升 >0.15
 *   - NORMAL: 与基线接近
 *
 * @return AIPrediction 结构
 */
AIPrediction analyzeAIPrediction() {
    AIPrediction result;

    // 如果AI模型未加载或预测无效，返回默认值
    if (!aiModelLoaded || !aiPredictionValid) {
        result.norm_prob = 1.0;
        result.mi_prob = 0.0;
        result.sttc_prob = 0.0;
        result.cd_prob = 0.0;
        result.hyp_prob = 0.0;
        result.alert_level = 0;
        result.description = "AI Not Available";
        result.result_code = static_cast<uint8_t>(AIResultCode::NOT_AVAILABLE);
        return result;
    }

    // 读取 EMA 平滑后的概率
    result.norm_prob = aiClassProbs[0];
    result.mi_prob   = aiClassProbs[1];
    result.sttc_prob = aiClassProbs[2];
    result.cd_prob   = aiClassProbs[3];
    result.hyp_prob  = aiClassProbs[4];

    // ── 个人基线管理 ──
    static float  baseNorm = -1, baseMI=0, baseHYP=0;  // 基线值
    static float  baseSum[5] = {0};
    static int    baseCnt = 0;
    static bool   baseReady = false;
    const unsigned long AI_BASELINE_DUR = 180000; // 3分钟

    if (!baseReady && millis() < AI_BASELINE_DUR + 5000) {
        // 收集阶段（开机后 3 分钟内）
        baseSum[0] += result.norm_prob;
        baseSum[1] += result.mi_prob;
        baseSum[4] += result.hyp_prob;
        baseCnt++;
        result.alert_level = 0;
        result.description = "AI calibrating...";
        result.result_code = static_cast<uint8_t>(AIResultCode::NOT_AVAILABLE);
        return result;
    } else if (!baseReady) {
        // 基线计算
        baseNorm = baseSum[0] / baseCnt;
        baseMI   = baseSum[1] / baseCnt;
        baseHYP  = baseSum[4] / baseCnt;
        baseReady = true;
        Serial.print("⚡ AI baseline: N="); Serial.print(baseNorm, 2);
        Serial.print(" MI="); Serial.print(baseMI, 2);
        Serial.print(" HYP="); Serial.println(baseHYP, 2);
    }

    // ── 相对偏离判断 ──
    float normDrop = baseNorm - result.norm_prob;          // NORM 下降幅度
    float abnRise  = (result.mi_prob + result.hyp_prob)    // 异常类上升幅度
                   - (baseMI + baseHYP);

    if (normDrop > 0.25f && abnRise > 0.25f) {
        result.alert_level = 2;
        result.description = "RED: Significant deviation from personal baseline";
        result.result_code = static_cast<uint8_t>(AIResultCode::HIGH_MI_HYP);
    } else if (normDrop > 0.15f || abnRise > 0.15f) {
        result.alert_level = 1;
        result.description = "YELLOW: Mild deviation from baseline";
        result.result_code = static_cast<uint8_t>(AIResultCode::CD_STTC_WARNING);
    } else {
        result.alert_level = 0;
        result.description = "NORMAL: Consistent with baseline";
        result.result_code = static_cast<uint8_t>(AIResultCode::NORMAL);
    }

    // 打印（仅变化时）
    if (DEBUG) {
        static int lastAIAlert = -1;
        if (result.alert_level != lastAIAlert) {
            lastAIAlert = result.alert_level;
            Serial.print("⚡ AI: Lv"); Serial.print(result.alert_level);
            Serial.print(" N:"); Serial.print(result.norm_prob, 2);
            Serial.print(" (base:"); Serial.print(baseNorm, 2);
            Serial.print(") drop:"); Serial.print(normDrop, 2);
            Serial.print(" abn:"); Serial.print(abnRise, 2);
            Serial.println();
        }
    }

    return result;
}

/**
 * HRV预警分析函数
 * 检测SDNN向下突变，根据突变幅度和持续时间判断警报级别
 * 
 * 预警规则：
 * - 红色预警：突变幅度 > 70% 且 持续 ≥ 30秒，或 SDNN < 25ms
 * - 黄色预警：突变幅度 40-70% 且 持续 ≥ 60秒
 * - 正常：突变幅度 < 40%
 * 
 * @return HRVAlert 结构
 */
HRVAlert analyzeHRVAlert() {
    HRVAlert result;
    unsigned long currentTime = millis();
    
    // 获取当前SDNN
    result.sdnn_current = _sdnn;
    result.sdnn_baseline = hrv_baseline_sdnn;
    
    // 如果基线未初始化或为0，返回正常
    if (!baseline_initialized || hrv_baseline_sdnn <= 0.0) {
        result.mutation_ratio = 0.0;
        result.alert_level = 0;
        result.recommendation = "Collecting baseline data...";
        result.condition_start_time = currentTime;
        result.result_code = static_cast<uint8_t>(HRVResultCode::BASELINE_INIT);
        result.rec_code = static_cast<uint8_t>(RecCode::MONITOR);
        return result;
    }

    // 计算突变幅度（只关注向下突变）
    if (result.sdnn_current < result.sdnn_baseline) {
        result.mutation_ratio = (result.sdnn_baseline - result.sdnn_current) / result.sdnn_baseline * 100.0;
    } else {
        // SDNN上升不做预警
        result.mutation_ratio = 0.0;
    }

    // 绝对底线检查：SDNN < 25ms 立即红色预警
    if (result.sdnn_current < SDNN_ABSOLUTE_MIN) {
        result.alert_level = 2;
        result.recommendation = "CRITICAL: SDNN too low! Stop immediately!";
        result.result_code = static_cast<uint8_t>(HRVResultCode::ABSOLUTE_LOW);
        result.rec_code = static_cast<uint8_t>(RecCode::CHECK_NOW);

        // 记录条件开始时间（如果是首次触发）
        if (currentHRV.alert_level != 2) {
            result.condition_start_time = currentTime;
        } else {
            result.condition_start_time = currentHRV.condition_start_time;
        }

        Serial.print("HRV RED ALERT (Absolute): SDNN=");
        Serial.print(result.sdnn_current);
        Serial.print("ms, Mutation=");
        Serial.print(result.mutation_ratio);
        Serial.println("%");

        return result;
    }

    // 检查红色预警条件：突变幅度 > 70%
    if (result.mutation_ratio > MUTATION_THRESHOLD_RED) {
        // 如果是首次进入红色条件，记录开始时间
        if (currentHRV.alert_level != 2) {
            result.condition_start_time = currentTime;
        } else {
            result.condition_start_time = currentHRV.condition_start_time;
        }

        // 检查持续时间是否满足要求（≥ 30秒）
        unsigned long duration = currentTime - result.condition_start_time;
        if (duration >= RED_DURATION_REQUIRED) {
            result.alert_level = 2;
            result.recommendation = "DANGER: Severe SDNN drop! Stop activity now!";
            result.result_code = static_cast<uint8_t>(HRVResultCode::SIGNIFICANT_MUTATION);
            result.rec_code = static_cast<uint8_t>(RecCode::STOP_EXERCISE);

            Serial.print("HRV RED ALERT: Mutation=");
            Serial.print(result.mutation_ratio);
            Serial.print("%, Duration=");
            Serial.print(duration / 1000);
            Serial.println("s");
        } else {
            // 持续时间不足，暂时保持当前级别或降级
            result.alert_level = currentHRV.alert_level;
            result.recommendation = "Monitoring SDNN drop...";
            result.result_code = static_cast<uint8_t>(HRVResultCode::SIGNIFICANT_MUTATION);
            result.rec_code = static_cast<uint8_t>(RecCode::MONITOR);

            if (DEBUG) {
                static unsigned long lastRedCondPrint = 0;
                if (millis() - lastRedCondPrint > 2000) {
                  lastRedCondPrint = millis();
                  Serial.print("HRV Red condition, but duration insufficient: ");
                  Serial.print(duration / 1000);
                  Serial.println("s");
                }
            }
        }
    }
    // 检查黄色预警条件：突变幅度 40-70%
    else if (result.mutation_ratio >= MUTATION_THRESHOLD_YELLOW) {
        // 如果是首次进入黄色条件，记录开始时间
        if (currentHRV.alert_level != 1 && currentHRV.alert_level != 2) {
            result.condition_start_time = currentTime;
        } else if (currentHRV.alert_level == 1) {
            result.condition_start_time = currentHRV.condition_start_time;
        } else {
            // 从红色降级到黄色，重新计时
            result.condition_start_time = currentTime;
        }

        // 检查持续时间是否满足要求（≥ 60秒）
        unsigned long duration = currentTime - result.condition_start_time;
        if (duration >= YELLOW_DURATION_REQUIRED) {
            result.alert_level = 1;
            result.recommendation = "WARNING: Moderate SDNN drop. Rest recommended.";
            result.result_code = static_cast<uint8_t>(HRVResultCode::MILD_MUTATION);
            result.rec_code = static_cast<uint8_t>(RecCode::REST_RECOMMENDED);

            Serial.print("HRV YELLOW ALERT: Mutation=");
            Serial.print(result.mutation_ratio);
            Serial.print("%, Duration=");
            Serial.print(duration / 1000);
            Serial.println("s");
        } else {
            // 持续时间不足
            result.alert_level = 0;
            result.recommendation = "Monitoring SDNN changes...";
            result.result_code = static_cast<uint8_t>(HRVResultCode::MILD_MUTATION);
            result.rec_code = static_cast<uint8_t>(RecCode::MONITOR);

            if (DEBUG) {
                static unsigned long lastYelCondPrint = 0;
                if (millis() - lastYelCondPrint > 2000) {
                  lastYelCondPrint = millis();
                  Serial.print("HRV Yellow condition, but duration insufficient: ");
                  Serial.print(duration / 1000);
                  Serial.println("s");
                }
            }
        }
    }
    // 正常状态：突变幅度 < 40%
    else {
        result.alert_level = 0;
        result.recommendation = "Normal HRV pattern";
        result.condition_start_time = currentTime;
        result.result_code = static_cast<uint8_t>(HRVResultCode::NORMAL);
        result.rec_code = static_cast<uint8_t>(RecCode::ALL_NORMAL);

        // HRV Normal 状态，无需打印，见健康报告 mut:X%
    }
    
    return result;
}

/**
 * 融合决策函数
 * 根据心率状态动态调整AI和HRV的权重
 * 
 * 融合规则：
 * 
 * 情况A：静息状态（心率 ≤ 90 BPM）- AI为主
 * | AI结果 | HRV结果 | 最终警报 |
 * |--------|---------|----------|
 * | 正常   | 正常    | 正常     |
 * | 正常   | 黄色    | 正常     |
 * | 正常   | 红色    | 黄色（升级）|
 * | 黄色   | 正常    | 黄色     |
 * | 黄色   | 黄色    | 黄色     |
 * | 黄色   | 红色    | 红色（升级）|
 * | 红色   | 任意    | 红色（不可降级）|
 * 
 * 情况B：运动状态（心率 > 90 BPM）- HRV为主
 * | AI结果 | HRV结果 | 最终警报 |
 * |--------|---------|----------|
 * | 任意   | 正常    | 正常     |
 * | 任意   | 黄色    | 黄色     |
 * | 任意   | 红色    | 红色     |
 * | 红色   | 任意    | 红色（优先级最高）|
 * 
 * @param ai AI预测结果
 * @param hrv HRV预警结果
 * @return FusionResult 融合决策结果
 */
FusionResult fuseDecisions(AIPrediction ai, HRVAlert hrv) {
    FusionResult result;
    
    // 判断当前状态
    result.is_rest_state = isRestState(_bpm);
    result.ai_result = ai.description;
    result.hrv_result = hrv.recommendation;
    
    if (result.is_rest_state) {
        // ===== 情况A：静息状态 - AI为主 =====
        if (ai.alert_level == 2) {
            // AI红色警报：不可降级，直接红色
            result.final_alert_level = 2;
            result.recommendation = "🔴 RED ALERT: AI detected high risk! Seek medical attention!";
            result.rec_code = static_cast<uint8_t>(RecCode::HIGH_RISK);
        }
        else if (ai.alert_level == 1) {
            // AI黄色警报
            if (hrv.alert_level == 2) {
                // HRV红色：升级为红色
                result.final_alert_level = 2;
                result.recommendation = "🔴 RED ALERT: Both AI and HRV indicate risk! Stop and rest!";
                result.rec_code = static_cast<uint8_t>(RecCode::CHECK_NOW);
            } else {
                // HRV正常或黄色：保持黄色
                result.final_alert_level = 1;
                result.recommendation = "🟡 YELLOW ALERT: AI warning detected. Monitor closely.";
                result.rec_code = static_cast<uint8_t>(RecCode::MONITOR);
            }
        }
        else {
            // AI正常
            if (hrv.alert_level == 2) {
                // HRV红色：升级为黄色（保守策略）
                result.final_alert_level = 1;
                result.recommendation = "🟡 CAUTION: HRV shows abnormality despite normal AI. Rest recommended.";
                result.rec_code = static_cast<uint8_t>(RecCode::REST_RECOMMENDED);
            } else {
                // HRV正常或黄色：保持正常
                result.final_alert_level = 0;
                result.recommendation = "✅ NORMAL: All indicators normal.";
                result.rec_code = static_cast<uint8_t>(RecCode::ALL_NORMAL);
            }
        }
    } else {
        // ===== 情况B：运动状态 - HRV为主 =====
        if (hrv.alert_level == 2) {
            // HRV红色警报：直接红色
            result.final_alert_level = 2;
            result.recommendation = "🔴 RED ALERT: Critical HRV change! Stop exercise immediately!";
            result.rec_code = static_cast<uint8_t>(RecCode::STOP_EXERCISE);
        }
        else if (hrv.alert_level == 1) {
            // HRV黄色警报
            result.final_alert_level = 1;
            result.recommendation = "🟡 WARNING: HRV showing stress. Consider reducing intensity.";
            result.rec_code = static_cast<uint8_t>(RecCode::REDUCE_EXERCISE);
        }
        else {
            // HRV正常
            // 但AI红色警报仍需保留最高优先级
            if (ai.alert_level == 2) {
                result.final_alert_level = 2;
                result.recommendation = "🔴 RED ALERT: AI detected critical pattern! Stop and check!";
                result.rec_code = static_cast<uint8_t>(RecCode::CHECK_NOW);
            } else {
                result.final_alert_level = 0;
                result.recommendation = "✅ NORMAL: Exercise parameters within safe range.";
                result.rec_code = static_cast<uint8_t>(RecCode::ALL_NORMAL);
            }
        }
    }
    
    // 仅在融合结果变化时打印（健康报告每 5 秒已覆盖融合数据）
    if (DEBUG) {
        static int lastFusionLv = -1;
        if (result.final_alert_level != lastFusionLv) {
            lastFusionLv = result.final_alert_level;
            Serial.print("⚡ Fusion change: Lv"); Serial.print(result.final_alert_level);
            Serial.print(" BPM:"); Serial.print(_bpm, 1);
            Serial.print(" "); Serial.print(result.is_rest_state ? "REST" : "EXER");
            Serial.print(" ai:"); Serial.print(ai.alert_level);
            Serial.print(" hrv:"); Serial.print(hrv.alert_level);
            Serial.print(" → "); Serial.println(result.recommendation);
        }
    }
    
    return result;
}

/**
 * 更新警报指示器（LED和蜂鸣器）
 * 根据不同的警报级别控制不同的灯光和声音模式
 * 
 * 警报级别0（正常）：蓝灯跟随心跳闪烁
 * 警报级别1（黄色）：黄灯（红+蓝）慢闪，蜂鸣器间歇"嘀...嘀..."声
 * 警报级别2（红色）：红灯快闪，蜂鸣器急促"嘀嘀嘀"连续声
 * 
 * @param result 融合决策结果
 */
void updateAlertIndicators(FusionResult result) {
    unsigned long currentTime = millis();
    
    // 所有static变量移到函数开头
    static unsigned long lastBeatTime = 0;        // 蓝灯心跳计时
    static unsigned long yellowLastChange = 0;    // 黄灯闪烁计时
    static unsigned long buzzerCycleStart = 0;    // 黄色蜂鸣器周期
    static unsigned long redLastChange = 0;       // 红灯闪烁计时
    static unsigned long redBuzzerCycleStart = 0; // 红色蜂鸣器周期
    
    // 常量定义
    const unsigned long YELLOW_BLINK_INTERVAL = 1000;  // 黄灯1秒间隔
    const unsigned long BUZZER_CYCLE = 2000;           // 黄色蜂鸣器2秒周期
    const unsigned long BUZZER_ON_TIME = 300;          // 黄色蜂鸣器响0.3秒（嘀）
    const unsigned long RED_BLINK_INTERVAL = 200;      // 红灯0.2秒间隔
    const unsigned long RED_BUZZER_CYCLE = 600;        // 红色蜂鸣器0.6秒周期
    const unsigned long RED_BUZZER_ON_TIME = 400;      // 红色蜂鸣器响0.4秒（嘀嘀）
    
    switch (result.final_alert_level) {
        case 0:  // 正常 - 蓝灯跟随心跳闪烁
            digitalWrite(RED_LED, HIGH);  // 共阳极：HIGH=熄

            // 蓝灯根据心率闪烁
            if (_ibi > 0) {
                unsigned long interval = (unsigned long)_ibi / 2;  // 半周期

                if (currentTime - lastBeatTime > interval) {
                    blueLedState = !blueLedState;
                    digitalWrite(BLUE_LED, blueLedState ? LOW : HIGH);  // 共阳极：LOW=亮
                    lastBeatTime = currentTime;
                }
            } else {
                digitalWrite(BLUE_LED, HIGH);  // 共阳极：HIGH=熄
            }
            
            // 蜂鸣器关闭
            digitalWrite(BUZZER_PIN, LOW);
            
            // 重置报警状态的静态变量，避免状态残留
            yellowLastChange = 0;
            buzzerCycleStart = 0;
            redLastChange = 0;
            redBuzzerCycleStart = 0;
            break;
            
        case 1:  // 黄色警报 - 黄灯慢闪，蜂鸣器间歇"嘀...嘀..."声
            // 黄灯 = 红灯 + 蓝灯同时亮（形成黄色），共阳极：LOW=亮
            if (currentTime - yellowLastChange > YELLOW_BLINK_INTERVAL) {
                redLedState = !redLedState;
                digitalWrite(RED_LED, redLedState ? LOW : HIGH);
                digitalWrite(BLUE_LED, redLedState ? LOW : HIGH);
                yellowLastChange = currentTime;
            }
            
            // 蜂鸣器间歇"嘀...嘀..."声（每2秒响0.3秒）
            {
                unsigned long cycleTime = currentTime - buzzerCycleStart;
                if (cycleTime > BUZZER_CYCLE) {
                    buzzerCycleStart = currentTime;
                    cycleTime = 0;
                }
                
                if (cycleTime < BUZZER_ON_TIME) {
                    digitalWrite(BUZZER_PIN, HIGH);  // 嘀
                } else {
                    digitalWrite(BUZZER_PIN, LOW);   // ...静默...
                }
            }
            
            // 重置红色警报状态
            redLastChange = 0;
            redBuzzerCycleStart = 0;
            break;
            
        case 2:  // 红色警报 - 红灯快闪，蜂鸣器急促"嘀嘀嘀"连续声
            // 红灯快速闪烁（共阳极：LOW=亮）
            if (currentTime - redLastChange > RED_BLINK_INTERVAL) {
                redLedState = !redLedState;
                digitalWrite(RED_LED, redLedState ? LOW : HIGH);
                redLastChange = currentTime;
            }

            digitalWrite(BLUE_LED, HIGH);  // 共阳极：HIGH=熄
            
            // 蜂鸣器急促"嘀嘀嘀"连续声（响0.4秒，停0.2秒，快速循环）
            {
                unsigned long redCycleTime = currentTime - redBuzzerCycleStart;
                if (redCycleTime > RED_BUZZER_CYCLE) {
                    redBuzzerCycleStart = currentTime;
                    redCycleTime = 0;
                }
                
                if (redCycleTime < RED_BUZZER_ON_TIME) {
                    digitalWrite(BUZZER_PIN, HIGH);  // 嘀嘀
                } else {
                    digitalWrite(BUZZER_PIN, LOW);   // 短暂停顿
                }
            }
            
            // 重置黄色警报状态
            yellowLastChange = 0;
            buzzerCycleStart = 0;
            break;
            
        default:
            // 默认关闭所有指示器（共阳极：HIGH=熄）
            digitalWrite(RED_LED, HIGH);
            digitalWrite(BLUE_LED, HIGH);
            digitalWrite(BUZZER_PIN, LOW);
            
            // 重置所有状态
            yellowLastChange = 0;
            buzzerCycleStart = 0;
            redLastChange = 0;
            redBuzzerCycleStart = 0;
            break;
    }
}

// ==================== 全链路健康报告 ====================
// 每 5 秒输出一次，覆盖全部 6 个数据环节
// 期望值基准: 心率 70 BPM → RR≈857ms, BPM≈70

// 信号统计（5秒窗口累计）
static int  sigAdcMin=4095, sigAdcMax=0;
static long sigAdcSum=0, sigAdcCnt=0;
static int  sigSatCnt=0;
static int  sigLmaMin=4095, sigLmaMax=0;

static void sigTrack(int rawVal, bool saturated, int16_t lma) {
  if (rawVal < sigAdcMin) sigAdcMin = rawVal;
  if (rawVal > sigAdcMax) sigAdcMax = rawVal;
  sigAdcSum += rawVal; sigAdcCnt++;
  if (saturated) sigSatCnt++;
  if (lma > 0 && lma < sigLmaMin) sigLmaMin = lma;
  if (lma > sigLmaMax) sigLmaMax = lma;
}

static void printHealthReport() {
  // 引用 ecg_processor 诊断变量
  extern PeakRejectCounters rejCounters;
  extern int diagPeakDetected, diagPeakAccepted;

  unsigned long sec = millis() / 1000;
  int adcAvg = (sigAdcCnt > 0) ? (int)(sigAdcSum / sigAdcCnt) : 0;

  Serial.println();
  Serial.print("┌── HRV2 HEALTH [");
  Serial.print(sec);
  Serial.println("s] ──────────────────────────");

  // ① 信号层
  Serial.print("│ SIG  ADC:");
  Serial.print(sigAdcMin); Serial.print("~"); Serial.print(sigAdcMax);
  Serial.print(" avg:"); Serial.print(adcAvg);
  Serial.print(" sat:"); Serial.print(sigSatCnt);
  Serial.print("  lMA:");
  if (sigLmaMin < 4095) { Serial.print(sigLmaMin); Serial.print("~"); Serial.print(sigLmaMax); }
  else { Serial.print("--"); }
  Serial.println();

  // ② R波检测层
  int totalRej = rejCounters.ampReject + rejCounters.motionReject
               + rejCounters.tpReject + rejCounters.rrReject;
  // 访问 checkForPeak 中的动态阈值（通过外部变量无法直接获取，使用间接方式）
  // medAmp 和 dynThreshold 是静态局部变量，这里用 extern 引入
  extern int16_t ampSorted[];
  extern int8_t  ampBufCount;
  int16_t medAmp = (ampBufCount > 0) ? ampSorted[ampBufCount / 2] : 0;
  int16_t dynThr = (medAmp > 0) ? max(20, (int)(medAmp * 0.35)) : 20;

  // 信号质量指数：acc/det 比值，1.0=完美  <0.5=差
  float sqi = (diagPeakDetected > 0) ? (float)diagPeakAccepted / diagPeakDetected : 0;

  Serial.print("│ PEAK det:"); Serial.print(diagPeakDetected);
  Serial.print(" acc:"); Serial.print(diagPeakAccepted);
  Serial.print(" rej:"); Serial.print(totalRej);
  Serial.print(" thr:"); Serial.print(dynThr);
  Serial.print(" medAmp:"); Serial.print(medAmp);
  Serial.print(" SQI:"); Serial.print(sqi, 2);
  Serial.println();
  Serial.print("│      rej:amp="); Serial.print(rejCounters.ampReject);
  Serial.print(" motion="); Serial.print(rejCounters.motionReject);
  Serial.print(" tp="); Serial.print(rejCounters.tpReject);
  Serial.print(" rr="); Serial.print(rejCounters.rrReject);
  Serial.println();

  // ③ RR 缓冲区层
  extern struct workingDataContainer workingData;
  int validRR = (workingData.recent_RR[19] > 0) ? 20 : workingData.RR_pos;
  if (validRR < 8 && workingData.initFlag) validRR = 8;
  Serial.print("│ RR   valid:"); Serial.print(validRR); Serial.print("/20");
  Serial.print(" pos:"); Serial.print((int)workingData.RR_pos);
  Serial.print(" init:"); Serial.print((int)workingData.initFlag);
  Serial.print(" [");
  int rrCount = (workingData.initFlag) ? validRR : workingData.RR_pos;
  if (rrCount > 20) rrCount = 20;
  for (int i = 0; i < rrCount; i++) {
    if (i > 0 && (i % 10 == 0)) { Serial.println(); Serial.print("│      "); }
    Serial.print(workingData.recent_RR[i]);
    Serial.print(" ");
  }
  Serial.println("]");

  // ④ HRV 指标层
  Serial.print("│ HRV  BPM:"); Serial.print(_bpm, 1);
  Serial.print(" IBI:"); Serial.print((int)_ibi);
  Serial.print(" SDNN:"); Serial.print(_sdnn, 1);
  Serial.print(" RMSSD:"); Serial.print(_rmssd, 1);
  Serial.print(" PNN50:"); Serial.print(_pnn50, 2);
  Serial.print(" risk:"); Serial.print(heartHealthRisk, 2);
  Serial.println();
  Serial.print("│      baseSDNN:"); Serial.print(hrv_baseline_sdnn, 1);
  Serial.print(" mut:"); Serial.print(currentHRV.mutation_ratio, 1);
  Serial.print("% ready:"); Serial.print(readyFlag);
  Serial.print(" leadOff:"); Serial.print(leadOffDetected);
  Serial.println();

  // ⑤ AI 推理层
  Serial.print("│ AI   N:"); Serial.print(aiClassProbs[0], 2);
  Serial.print(" MI:"); Serial.print(aiClassProbs[1], 2);
  Serial.print(" S:"); Serial.print(aiClassProbs[2], 2);
  Serial.print(" C:"); Serial.print(aiClassProbs[3], 2);
  Serial.print(" H:"); Serial.print(aiClassProbs[4], 2);
  Serial.print(" loaded:"); Serial.print(aiModelLoaded);
  Serial.print(" valid:"); Serial.print(aiPredictionValid);
  Serial.println();

  // ⑥ 融合决策层
  Serial.print("│ FUSE state:"); Serial.print(currentFusion.is_rest_state ? "REST" : "EXER");
  Serial.print(" aiLv:"); Serial.print(currentAI.alert_level);
  Serial.print(" hrvLv:"); Serial.print(currentHRV.alert_level);
  Serial.print(" final:"); Serial.print(currentFusion.final_alert_level);
  Serial.print(" rec:"); Serial.print(currentFusion.rec_code);
  Serial.println();

  Serial.println("└──────────────────────────────────────────");

  // 重置窗口计数器
  sigAdcMin=4095; sigAdcMax=0; sigAdcSum=0; sigAdcCnt=0; sigSatCnt=0;
  sigLmaMin=4095; sigLmaMax=0;
  resetDiagCounters();
}

// -------------------- Setup --------------------
void setup() {
  // 设置串口
  Serial.begin(115200);
  delay(5000); // 等待串口稳定
  Serial.println("System starting...");
  
  // 初始化GPIO引脚
  pinMode(ECG_OUTPUT, INPUT);      // AD8232 OUTPUT
  pinMode(ECG_LO_MINUS, INPUT);    // AD8232 LO- -> 修正为INPUT
  pinMode(ECG_LO_PLUS, INPUT);     // AD8232 LO+ -> 修正为INPUT
  pinMode(BUZZER_PIN, OUTPUT);     // 蜂鸣器
  pinMode(RED_LED, OUTPUT);        // 红色LED
  pinMode(BLUE_LED, OUTPUT);       // 蓝色LED
  
  // 初始化蜂鸣器和LED（共阳极：LOW=亮, HIGH=熄）
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(RED_LED, HIGH);
  digitalWrite(BLUE_LED, HIGH);
  
  // 初始化ECG处理器（RR间期范围、峰值检测参数）
  initECGProcessor();

  // 初始化BLE
  Serial.println("Starting BLE work!");
  BLEDevice::setMTU(512);  // BLE 5.0 规范最大值，避免数据分片
  BLEDevice::init("ESP32_ECG_Monitor"); // BLE设备名称
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  // 创建BLE服务
  BLEService *pService = pServer->createService(SERVICE_UUID);
  
  // 创建HRV数据特征值 + CCCD描述符（微信订阅notify必需）
  pHRVCharacteristic = pService->createCharacteristic(
                         HRV_CHARACTERISTIC_UUID,
                         BLECharacteristic::PROPERTY_READ |
                         BLECharacteristic::PROPERTY_WRITE |
                         BLECharacteristic::PROPERTY_NOTIFY
                       );
  pHRVCharacteristic->addDescriptor(new BLE2902());

  // 创建波形数据特征值 + CCCD描述符
  pWaveformCharacteristic = pService->createCharacteristic(
                              WAVEFORM_CHARACTERISTIC_UUID,
                              BLECharacteristic::PROPERTY_READ |
                              BLECharacteristic::PROPERTY_WRITE |
                              BLECharacteristic::PROPERTY_NOTIFY
                            );
  pWaveformCharacteristic->addDescriptor(new BLE2902());

  // 创建状态数据特征值 + CCCD描述符
  pStatusCharacteristic = pService->createCharacteristic(
                            STATUS_CHARACTERISTIC_UUID,
                            BLECharacteristic::PROPERTY_READ |
                            BLECharacteristic::PROPERTY_WRITE |
                            BLECharacteristic::PROPERTY_NOTIFY
                          );
  pStatusCharacteristic->addDescriptor(new BLE2902());
  
  // 开始服务
  pService->start();
  
  // 设置广播
  BLEAdvertising *pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(false);
  pAdvertising->setMinPreferred(0x0);
  
  // 启动广播
    delay(500);
  BLEDevice::startAdvertising();
  Serial.println("Waiting a client connection to notify...");
  Serial.println("BLE work is Done!");
  initializeAIModel();
  initBaselineSystem();
  
  Serial.println("Setup completed, starting ECG monitoring...");
}

// -------------------- Main Loop --------------------
void loop() {
  sampleECG();

  // 导联脱落检测 — 加去抖（持续3秒才确认脱落）
  bool rawLeadOff = detectLeadOff();
  if (rawLeadOff) {
    if (leadOffStartTime == 0) {
      leadOffStartTime = millis();  // 开始计时
    } else if (!leadOffConfirmed && (millis() - leadOffStartTime >= LEAD_OFF_DEBOUNCE)) {
      leadOffConfirmed = true;      // 确认脱落
    }
  } else {
    leadOffStartTime = 0;
    leadOffConfirmed = false;
  }
  leadOffDetected = leadOffConfirmed;

  runAIInferenceIfNeeded();  // AI推理只需环形缓冲区数据，不依赖HRV就绪

  if (leadOffDetected) {
    handleLeadOff();
    heartHealthRisk = 0.0;
  } else {
    if (readyFlag) {
      
      // --- 双算法融合核心流程 ---
      updateBaseline(_sdnn);
      if (aiModelLoaded && aiPredictionValid) {
        currentAI = analyzeAIPrediction();
      } else {
        currentAI.norm_prob = 1.0;
        currentAI.mi_prob = 0.0;
        currentAI.sttc_prob = 0.0;
        currentAI.cd_prob = 0.0;
        currentAI.hyp_prob = 0.0;
        currentAI.alert_level = 0;
        currentAI.description = "AI Not Available";
        currentAI.result_code = static_cast<uint8_t>(AIResultCode::NOT_AVAILABLE);
      }

      currentHRV = analyzeHRVAlert();
      currentFusion = fuseDecisions(currentAI, currentHRV);
      static unsigned long lastIndicatorUpdate = 0;
      if (millis() - lastIndicatorUpdate > ALERT_UPDATE_INTERVAL) {
        updateAlertIndicators(currentFusion);
        lastIndicatorUpdate = millis();
      }

      // 事件驱动：状态或融合结果变化时发送
      sendStatusEvent();
      sendFusionEvent();

      // 重置导联脱落追踪（恢复正常）
      if (lastSentLeadOff) {
        lastSentLeadOff = false;
        lastSentFlags = 0xFF;
      }

      // BLE 波形传输（每100ms，二进制格式）
      static unsigned long lastWaveformSend = 0;
      if (millis() - lastWaveformSend > 100) {
        sendWaveformData();
        lastWaveformSend = millis();
      }

      // BLE HRV指标（每秒，二进制格式）
      static unsigned long lastPeriodicSend = 0;
      if (millis() - lastPeriodicSend > 1000) {
        sendHRVMetrics();
        lastPeriodicSend = millis();
      }
    } else {
      // ECG 数据尚未就绪（收集前20个RR间期中）
      digitalWrite(RED_LED, LOW);   // 共阳极：LOW=亮红灯提示未就绪
      digitalWrite(BLUE_LED, HIGH);  // 共阳极：HIGH=熄
      digitalWrite(BUZZER_PIN, LOW);
    }
  }
  
  // BLE 断线重连
  if (oldDeviceConnected && !deviceConnected) {
    delay(500);
    BLEDevice::startAdvertising();
    Serial.println("Restarted advertising");
    oldDeviceConnected = deviceConnected;
  }
  if (!oldDeviceConnected && deviceConnected) {
    Serial.println("Client connected");
    oldDeviceConnected = deviceConnected;
  }

  // ── 全链路信号跟踪（每次采样累积）──
  {
    extern int16_t ampSorted[];
    extern int8_t  ampBufCount;
    int16_t rawVal = ecgBuffer[(bufferIndex - 1 + BUFFER_SIZE) % BUFFER_SIZE];
    bool saturated = (rawVal <= 50 || rawVal >= 4000);
    int8_t prevPos = (workingData.buffPos - 1 + 100) % 100;
    int16_t lma = workingData.hrMovAvg[prevPos];
    sigTrack(rawVal, saturated, lma);
  }

  // ── 健康报告：每 5 秒输出 ──
  static unsigned long lastHealthReport = 0;
  if (millis() - lastHealthReport >= 5000) {
    printHealthReport();
    lastHealthReport = millis();
  }

  delay(1);

}

