/**
 * @file ecg_processor.cpp
 * @brief ECG信号处理实现 - HRV分析算法
 */

#include "ecg_processor.h"
#include <math.h>

// ==================== 全局变量定义 ====================

struct workingDataContainer workingData;
boolean readyFlag = false;

// 用户配置参数
int8_t Verbose = 0;  // 关闭逐拍输出，健康报告每5秒已覆盖所有HRV指标
int8_t report_hr = 0;  // 0=关闭, 1=每秒sMA/lMA输出（健康报告已覆盖）
int8_t thresholding = 1;
float max_bpm = 100;  // 与 600ms 不应期一致
float min_bpm = 45;
bool DEBUG = true;

// 内部状态变量
// 注意: largestVal 是 findMax 的唯一输出（R波峰值），其余均为 findMax 内部 scratch
int largestVal = 0;
int16_t max_RR;
int16_t min_RR;
long rrDiff;

// 诊断计数器（全局，供 main.cpp 健康报告使用）
PeakRejectCounters rejCounters;
int diagPeakDetected = 0;
int diagPeakAccepted = 0;

// ==================== 辅助函数实现 ====================

/**
 * @brief 查找 ROI 区域内的 R 波峰值，处理 ADC 削波
 *
 * 削波（clipping）发生在信号超出 ADC 量程时（>1020 且变化<5），连续多个点被钳位在最大值。
 * 此时峰值位置取削波区间的中点，而非最大值点。
 *
 * @return 相对于当前 R 波起点的峰值位置（毫秒偏移）
 */
int findMax(int16_t arr[], int arrLen, struct workingDataContainer &data) {
  // 内部 scratch 变量（仅在此函数内使用）
  int largestValPos = 0;
  int clippingcount = 0, clipStart = 0, clipEnd = 0, lastVal = 0;
  int8_t clipFlag = 0;

  largestVal = 0;

  for (int i = 0; i < arrLen; i++) {
    // 检测 ADC 饱和削波（12-bit ADC: >4080 = 接近轨电压）
    if ((abs(lastVal - arr[i]) <= 5) && (arr[i] > 4080)) {
      if (clipFlag == 0) {
        clipFlag = 1;
        clipStart = i;
      } else {
        clippingcount++;
      }
    } else {
      if (clipFlag == 1) clipEnd = i;
    }

    lastVal = arr[i];

    if (arr[i] > largestVal) {
      largestVal = arr[i];
      largestValPos = i;
    }

    // 严重削波时用削波区间的中点作为峰值位置
    if (clippingcount > 3) {
      largestValPos = clipStart + ((clipEnd - clipStart) / 2);
    }
  }

  return data.curPeakEnd - (arrLen - largestValPos);
}

/**
 * @brief 计算标准差
 */
float getStdFloat(int16_t data[], int16_t dataLen) {
  float sqSum = 0.0;
  float diff = 0.0;
  float dataMean = getMeanFloat(data, dataLen);
  
  for (int i = 0; i < dataLen; i++) {
    diff = data[i] - dataMean;
    sqSum += (diff * diff);
  }
  
  return sqrt(sqSum / dataLen);
}

/**
 * @brief 计算整型数组平均值
 */
float getMeanFloat(int16_t data[], int16_t datalen) {
  float sum = 0;
  for (int i = 0; i < datalen; i++) sum += data[i];
  return sum / datalen;
}

float getMeanFloatl(long data[], int16_t datalen) {
  float sum = 0;
  for (int i = 0; i < datalen; i++) sum += data[i];
  return sum / datalen;
}

// ==================== 核心ECG处理函数 ====================

/**
 * @brief 读取 ECG 传感器并进行预处理
 *
 * 处理流程：
 * 1. analogRead 读取原始值（0-4095, 12-bit ADC）
 * 2. 饱和过滤（轨电压钳位到 MA，防止污染基线）
 * 3. 移动平均滤波（99 样本 ≈ 1 秒窗口，跟踪 DC 基线）
 */
// ═══════════════════════════════════════════
//  短 MA（5 样本 = 50ms，跟踪 R 波快速跳变）
// ═══════════════════════════════════════════
#define SHORT_MA_SIZE 5
static int16_t shortMABuf[SHORT_MA_SIZE] = {0};
static int8_t  shortMAPos = 0;
static int32_t shortMASum = 0;
static int8_t  shortMACount = 0;

void readSensors(struct workingDataContainer &data) {
  // 1. 读原始 ADC
  int16_t rawVal = analogRead(ECG_OUTPUT);

  // 2. 50Hz 工频陷波：100Hz 采样下，2点移动平均在 50Hz 处产生零点
  //    y[n] = (x[n] + x[n-1]) / 2  →  H(z) = (1+z⁻¹)/2  → null @ 50Hz
  static int16_t notchPrev = 0;
  static bool notchInit = false;
  if (!notchInit) { notchPrev = rawVal; notchInit = true; }
  int16_t notched = (rawVal + notchPrev) / 2;
  notchPrev = rawVal;

  // 3. 尖峰抑制：相对前一滤波值跳变 >800 ADC 单位视为尖峰，钳制
  static int16_t spikePrev = 0;
  static bool spikeInit = false;
  if (!spikeInit) { spikePrev = notched; spikeInit = true; }
  int16_t spikeLimit = 800;
  if (notched - spikePrev > spikeLimit) notched = spikePrev + spikeLimit;
  else if (spikePrev - notched > spikeLimit) notched = spikePrev - spikeLimit;
  spikePrev = notched;

  // 4. 饱和过滤（轨电压用长 MA 填充，防止污染基线）
  int16_t cleanVal = notched;
  if (cleanVal < 50 || cleanVal > 4000) {
    int8_t prevPos = (data.buffPos - 1 + 100) % 100;
    cleanVal = data.hrMovAvg[prevPos];
  }

  data.curVal = cleanVal;

  // 5. 更新短 MA（5 样本=50ms，紧跟信号快速变化）
  shortMASum += cleanVal - shortMABuf[shortMAPos];
  shortMABuf[shortMAPos] = cleanVal;
  shortMAPos = (shortMAPos + 1) % SHORT_MA_SIZE;
  if (shortMACount < SHORT_MA_SIZE) shortMACount++;

  // 6. 更新长 MA（99 样本=990ms，代表慢速基线）
  data.movAvgSum += data.curVal;
  data.movAvgSum -= data.hrData[data.oldestValuePos];
  data.hrMovAvg[data.buffPos] = data.movAvgSum / data.windowSize;
  data.hrData[data.buffPos] = data.curVal;
}

/**
 * @brief R 波实时检测 — 移动平均交叉法
 *
 * 核心思路：
 * - 信号值 > 移动平均 → 进入 R 波上升段（peakFlag=1），持续记录到 ROI 缓冲区
 * - 信号值 ≤ 移动平均 → R 波下降段，结束本次峰值收集
 * - 在 ROI 区域中通过 findMax() 定位精确峰值位置
 * - RR 间期 = 相邻两次峰值的时间差 × 10ms（采样间隔）
 *
 * 这是一种轻量级实时 R 波检测方法，适合嵌入式场景。
 * 相比 Pan-Tompkins 算法省去了带通滤波和自适应阈值，但对运动伪影更敏感。
 */
// ═══════════════════════════════════════════
//  自适应 R 波检测参数
// ═══════════════════════════════════════════
#define R_PEAK_THRESHOLD_MIN  20    // 绝对最低阈值（ADC单位）
#define R_PEAK_RATIO          0.35  // 阈值 = 近期峰振幅中位数 × 此比例
#define MOTION_ARTIFACT_RATIO 4.0   // 振幅 > 近期中位数×4.0 → 运动伪影（放宽以减少误拒）
#define AMP_BUF_SIZE          8     // 近期峰振幅环形缓冲区大小

// 近期有效 R 波振幅有序环形缓冲区（插入时排序，取中位数 O(1)）
int16_t ampSorted[AMP_BUF_SIZE] = {0};
int8_t  ampBufCount = 0;

// P1: 插入时维护有序性（插入排序，~1Hz，8 个元素微不足道）
static void recordPeakAmp(int16_t amp) {
  if (amp < R_PEAK_THRESHOLD_MIN || amp > 1500) return;  // 拒绝异常值（>1500 远超正常 ECG 峰振幅）
  // 找到插入位置
  int8_t i;
  for (i = ampBufCount; i > 0 && ampSorted[i - 1] > amp; i--)
    ampSorted[i] = ampSorted[i - 1];
  ampSorted[i] = amp;
  if (ampBufCount < AMP_BUF_SIZE) ampBufCount++;
}

// O(1) 读取中位数（100Hz 热路径，已排序直接取）
static int16_t getMedianAmp() {
  return (ampBufCount > 0) ? ampSorted[ampBufCount / 2] : R_PEAK_THRESHOLD_MIN;
}

// 记录上一个有效 R 波振幅（用于 T 波过滤）
static int16_t lastRwaveAmp = 0;
static int16_t lastRwaveMA = 0;

// 获取 int16 数组中位数
static int16_t median16(int16_t *arr, int n) {
  int16_t sorted[20];
  memcpy(sorted, arr, n * sizeof(int16_t));
  for (int i = 0; i < n - 1; i++)
    for (int j = i + 1; j < n; j++)
      if (sorted[i] > sorted[j]) { int16_t t = sorted[i]; sorted[i] = sorted[j]; sorted[j] = t; }
  return sorted[n / 2];
}

void checkForPeak(struct workingDataContainer &data) {
  // 不应期：从 max_bpm 推导
  static unsigned long lastPeakTime = 0;
  unsigned long now = millis();
  unsigned long refractory = (unsigned long)(60000.0 / max_bpm);
  if (data.peakFlag == 0 && (now - lastPeakTime) < refractory) return;

  // 预热：等长 MA 填满（100 样本=1秒）后才开始检测，避免 lMA=0 误检
  if (data.absoluteCount < 100) return;

  // ═══════════════════════════════════════════
  // 双 MA 差值法：短 MA(50ms) - 长 MA(990ms)
  // ═══════════════════════════════════════════
  int16_t shortMA = (shortMACount > 0) ? (int16_t)(shortMASum / shortMACount) : 0;
  int8_t prevPos = (data.buffPos - 1 + 100) % 100;
  int16_t longMA  = data.hrMovAvg[prevPos];

  // 长 MA 有效性检查：启动时 lMA≈0（缓冲区尚未填满），跳过以避免虚假峰值
  if (longMA < 50) return;

  int16_t absDiff = abs(shortMA - longMA);

  // 快速驳回：差值不足或方向错误（R 波应为正向，shortMA > longMA）
  if (absDiff <= R_PEAK_THRESHOLD_MIN) return;
  if (shortMA <= longMA) return;  // 仅检测正向 R 波，拒绝 S 波/噪声谷

  // 自适应阈值（封顶 1500，防止冷启动异常值撑爆阈值）
  int16_t medAmp = getMedianAmp();
  int16_t dynThreshold = (medAmp > 0)
    ? max((int16_t)R_PEAK_THRESHOLD_MIN, (int16_t)(medAmp * R_PEAK_RATIO))
    : R_PEAK_THRESHOLD_MIN;
  if (dynThreshold > 1500) dynThreshold = 1500;  // 上限保护

  // R 波上升 → 开始收集 ROI
  static unsigned long peakStartMs = 0;
  if (absDiff > dynThreshold && data.peakFlag == 0) {
    data.peakFlag = 1;
    data.ROIPos = 0;
    peakStartMs = now;
    // 逐拍输出已关闭，见健康报告 PEAK 行
  }

  // 收集 ROI 样本
  if (data.peakFlag == 1) {
    if (data.ROIPos < 60) {
      data.ROI[data.ROIPos++] = data.curVal;
    }
  }

  // QRS 结束条件：差值回落 或 超时 250ms
  bool qrsDone = (data.peakFlag == 1) && (
    absDiff <= (dynThreshold / 2) ||
    (now - peakStartMs) >= 250
  );

  if (qrsDone) {
    data.peakFlag = 0;
    lastPeakTime = now;

    if (data.ROIPos < 2) return;  // ROI 太短，噪声

    // 在 ROI 中找偏离最大的值作为 R 波峰值
    int16_t peakVal = data.ROI[0];
    for (int8_t i = 1; i < data.ROIPos; i++) {
      if (abs(data.ROI[i] - longMA) > abs(peakVal - longMA))
        peakVal = data.ROI[i];
    }

    // 计算 RR
    data.lastRR = data.curRR;
    data.lastPeak = data.curPeak;
    data.curPeak = data.absoluteCount;
    data.curRR = (data.curPeak - data.lastPeak) * 10;
    largestVal = peakVal;

    // 逐拍输出已关闭，见健康报告 RR 行

    diagPeakDetected++;  // 诊断: QRS 完成计数

    // ── 四道验证门 ──
    int16_t curAmp = abs(peakVal - longMA);
    if (curAmp < R_PEAK_THRESHOLD_MIN)      { rejCounters.ampReject++;    return; } // 门1: 振幅
    if (ampBufCount >= 4 && curAmp > medAmp * MOTION_ARTIFACT_RATIO) { rejCounters.motionReject++; return; } // 门2: 伪影
    // 门3: T/P波 — 用中位振幅×0.35 替代 单峰振幅×0.5，防止漂移
    if (ampBufCount >= 3) {
      int16_t medAmpTP = getMedianAmp();
      if (medAmpTP > 0 && curAmp < medAmpTP * 0.35f) { rejCounters.tpReject++; return; }
    }
    if (data.lastPeak > 0 && (data.curRR > max_RR || data.curRR < min_RR)) { rejCounters.rrReject++; return; } // 门4: RR

    if (data.initFlag != 0) validatePeak(data);
    else updatePeak(data);
  }
}

/**
 * @brief 验证 R 波峰值有效性
 *
 * P2 改进: 用 RR 中位数替代均值计算自适应窗口
 * 中位数对异常值不敏感 → 即使 20 个 RR 中有几个噪声值，窗口也不会被带偏
 */
void validatePeak(struct workingDataContainer &data) {
  // 调用者已保证 initFlag != 0，无需重复检查
  // 有效 RR 计数：buffer 满 20 个后用 20，否则用实际已填充数
  int validCount = (data.recent_RR[19] > 0) ? 20 : data.RR_pos;
  if (validCount < 8) validCount = 8;  // 最少 8 个（initFlag 已置位）

  int16_t rrMedian = median16(data.recent_RR, validCount);

  // 自适应窗口：±30% 或 ±300ms，取较宽者
  int16_t window = ((rrMedian * 0.3) <= 300) ? 300 : (int16_t)(0.3 * rrMedian);
  data.lower_threshold = rrMedian - window;
  data.upper_threshold = rrMedian + window;

  if (data.curRR < data.upper_threshold && data.curRR > data.lower_threshold) {
    updatePeak(data);
  }
}

/**
 * @brief 将有效 R 波存入环形缓冲区，触发 HRV 计算
 *
 * 当收集到 20 个连续的 RR 间期后（RR_pos 回绕到 0），
 * 设置 initFlag=1 表示数据充足，后续每次新的 R 波都会重新计算全套 HRV 指标。
 */
void updatePeak(struct workingDataContainer &data) {
  diagPeakAccepted++;  // 诊断: 通过全部验证门

  // 记录当前确认有效的 R 波振幅和对应基线（绝对 ADC 值）
  lastRwaveAmp = largestVal;
  lastRwaveMA  = data.hrMovAvg[data.buffPos > 0 ? data.buffPos - 1 : 99];

  // P1: 将确认有效的 R 波绝对振幅喂给自适应阈值环形缓冲
  // 前 2 个峰值暂不录入（防止启动阶段 lMA 未稳定导致阈值膨胀）
  static uint16_t peakCount = 0;
  peakCount++;
  if (peakCount >= 3) {
    recordPeakAmp(abs(largestVal - lastRwaveMA));
  }
  // 阈值保护：peakCount 为 uint16_t，按需 reset 防止 debug 刷屏
  // （peakCount 本身用作自适应阈值计数器，无需 reset）

  // 存储RR间期
  data.recent_RR[data.RR_pos] = data.curRR;
  data.RR_pos++;

  // 逐拍输出已关闭，见健康报告 RR valid/pos

  // 收集 8 个 RR 间期后即可开始 HRV 计算（原 20 个，首次等待太久）
  // 但 RR_pos 必须到 20 才回绕，保证 calcMeasures() 的 20 元素缓冲区完整
  if (data.RR_pos >= 8 && data.initFlag == 0) {
    data.initFlag = 1;
    Serial.println("initFlag=1 (8 peaks collected)");
  }
  if (data.RR_pos >= 20) {
    data.RR_pos = 0;
  }

  calcMeasures(data);

  if (Verbose) {
    Serial.print("curRR:");
    Serial.print(data.curRR);
    Serial.print(", curPeak:");
    Serial.println(data.curPeak);
  }
}

/**
 * @brief 计算相邻 RR 间期差值及平方差
 *
 * 这些差值用于后续计算 SDSD 和 RMSSD 指标。
 * RRDiff[0..18] = |RR[i+1] - RR[i]|，RRSqDiff[i] = RRDiff[i]²
 */
void calcRRMeasures(struct workingDataContainer &data) {
  // 有效 RR 计数
  int validCount = (data.recent_RR[19] > 0) ? 20 : data.RR_pos;
  if (validCount < 2) return;

  for (int i = 0; i < validCount - 1; i++) {
    int p0, p1;
    if (validCount == 20) {
      // 满缓冲：从 RR_pos 开始环形遍历
      p0 = (data.RR_pos + i) % 20;
      p1 = (data.RR_pos + i + 1) % 20;
    } else {
      // 未满缓冲：顺序遍历 0..validCount-1
      p0 = i;
      p1 = i + 1;
    }
    rrDiff = abs(data.recent_RR[p1] - data.recent_RR[p0]);
    data.RRDiff[i] = rrDiff;
    data.RRSqDiff[i] = rrDiff * rrDiff;
  }
  // 清零尾部
  for (int i = validCount - 1; i < 20; i++) {
    data.RRDiff[i] = 0;
    data.RRSqDiff[i] = 0;
  }
}

/**
 * @brief 计算所有HRV指标
 */
void calcMeasures(struct workingDataContainer &data) {
  // 有效 RR 计数（与 validatePeak 保持一致）
  int validCount = (data.recent_RR[19] > 0) ? 20 : data.RR_pos;
  if (validCount < 8) validCount = 8;

  calcRRMeasures(data);

  data.rrMean = getMeanFloat(data.recent_RR, validCount);
  data.nn20 = 0;
  data.nn50 = 0;

  int diffCount = validCount - 1;
  if (diffCount < 1) diffCount = 1;
  for (int i = 0; i < diffCount; i++) {
    if (data.RRDiff[i] >= 20) data.nn20++;
    if (data.RRDiff[i] >= 50) data.nn50++;
  }

  // 计算HRV指标（使用有效计数）
  data.bpm = 60000.0 / data.rrMean;
  data.ibi = data.rrMean;
  data.sdnn = getStdFloat(data.recent_RR, validCount);
  data.sdsd = getStdFloat(data.RRDiff, diffCount);
  data.rmssd = pow(getMeanFloatl(data.RRSqDiff, diffCount), 0.5);
  data.pnn20 = float(data.nn20) / validCount;
  data.pnn50 = float(data.nn50) / validCount;

  // 数据准备完成，输出结果
  if (data.initFlag == 1) {
    readyFlag = true;
    syncHRVToMainVariables();
    // 逐拍输出已关闭，见健康报告 HRV 行
  }
}

/**
 * @brief 100Hz 定时采样 — 主循环每 10ms 调用一次
 *
 * 将采样值写入 main.cpp 中定义的 ecgBuffer[] 环形缓冲区，
 * 供 BLE 波形发送和 AI 推理（取最近 1000 点 = 10 秒数据）共用。
 */
void sampleECG() {
  static unsigned long lastSampleTime = 0;
  extern int16_t ecgBuffer[];
  extern int bufferIndex;

  unsigned long currentTime = millis();
  
  // 100Hz采样（每10ms）
  if (currentTime - lastSampleTime >= 10) {
    lastSampleTime = currentTime;
    
    readSensors(workingData);
    checkForPeak(workingData);

    // 将采样数据存入环形缓冲区（用于BLE波形传输和AI推理）
    ecgBuffer[bufferIndex] = workingData.curVal;
    bufferIndex++;
    if (bufferIndex >= BUFFER_SIZE) {
      bufferIndex = 0;  // 环形缓冲区回绕
    }

    // 每秒输出一次信号快照（短MA vs 长MA）
    static unsigned long lastReportPrint = 0;
    if (report_hr && millis() - lastReportPrint >= 1000) {
      int16_t sMA = (shortMACount > 0) ? (int16_t)(shortMASum / shortMACount) : 0;
      int8_t prevPos = (workingData.buffPos - 1 + 100) % 100;
      int16_t lMA = workingData.hrMovAvg[prevPos];
      Serial.print("sMA:"); Serial.print(sMA);
      Serial.print(" lMA:"); Serial.print(lMA);
      Serial.print(" raw:"); Serial.println(workingData.curVal);
      lastReportPrint = millis();
    }

    // 更新缓冲区指针
    workingData.buffPos++;
    workingData.oldestValuePos++;

    if (workingData.buffPos >= 100) workingData.buffPos = 0;
    if (workingData.oldestValuePos >= 100) workingData.oldestValuePos = 0;

    workingData.absoluteCount++;
  }
}

/**
 * @brief 导联脱落检测
 */
bool detectLeadOff() {
  bool loMinusHigh = digitalRead(ECG_LO_MINUS) == HIGH;
  bool loPlusHigh = digitalRead(ECG_LO_PLUS) == HIGH;
  
  // 任一LO引脚为HIGH表示导联脱落
  return (loMinusHigh || loPlusHigh);
}

// ==================== 初始化 ====================

/**
 * @brief 初始化ECG处理器
 */
void initECGProcessor() {
  max_RR = (60.0 / min_bpm) * 1000.0;
  min_RR = (60.0 / max_bpm) * 1000.0;

  memset(&workingData, 0, sizeof(workingDataContainer));
  // 恢复非零默认值（memset 会把所有字段清零）
  workingData.windowSize      = 99;
  workingData.oldestValuePos  = 1;
  workingData.upper_threshold = 1;

  readyFlag = false;
  Serial.print("ECG Processor Init | RR range: ");
  Serial.print(min_RR); Serial.print("-"); Serial.println(max_RR);
}

/**
 * @brief 将workingData中的HRV指标同步到main.cpp的全局变量
 * 
 * 此函数将 workingData 中计算的 HRV 指标复制到 main.cpp 中定义的全局变量，
 * 确保主程序可以使用最新的 HRV 数据进行AI推理、BLE传输和融合决策。
 */
void syncHRVToMainVariables() {
  // 注意：这些变量的 extern 声明已在 ecg_processor.h 中定义
  // 无需在此处重复声明，直接使用即可
  
  // 同步所有 HRV 指标
  _bpm = workingData.bpm;
  _ibi = workingData.ibi;
  _sdnn = workingData.sdnn;
  _sdsd = workingData.sdsd;
  _rmssd = workingData.rmssd;
  _pnn20 = workingData.pnn20;
  _pnn50 = workingData.pnn50;
}

// ==================== 诊断函数 ====================

/**
 * @brief 重置5秒窗口诊断计数器
 */
void resetDiagCounters() {
  rejCounters.ampReject = 0;
  rejCounters.motionReject = 0;
  rejCounters.tpReject = 0;
  rejCounters.rrReject = 0;
  diagPeakDetected = 0;
  diagPeakAccepted = 0;
}
