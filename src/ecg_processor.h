/**
 * @file ecg_processor.h
 * @brief ECG信号处理模块 - 心率变异性(HRV)分析
 * 
 * 功能：
 * - ECG信号采集和预处理
 * - R波峰值检测
 * - HRV指标计算（BPM, IBI, SDNN, RMSSD等）
 * - 导联脱落检测
 */

#ifndef ECG_PROCESSOR_H
#define ECG_PROCESSOR_H

#include <Arduino.h>

// ==================== 硬件引脚 & 缓冲区常量 ====================
// 单一定义源，main.cpp 和 ecg_processor.cpp 共享
//
// 引脚分配 (v2 — 2026-05-08):
//   原因: ESP32-S3 Super Mini 的 GPIO 6-11 被 OPI PSRAM 占用，ADC 读取始终饱和(1023)
//   旧分配 → 新分配:
//     ECG_OUTPUT : GPIO 10 → GPIO 2  (ADC1_CH1, AD8232 模拟输出)
//     ECG_LO-    : GPIO  9 → GPIO 4  (数字输入, 导联脱落检测)
//     ECG_LO+    : GPIO  8 → GPIO 5  (数字输入, 导联脱落检测)
//     RED_LED    : GPIO  6 → GPIO 13 (数字输出)
//     BLUE_LED   : GPIO  7 → GPIO 1  (数字输出; CDC_USB=1 时 UART0 TX 未使用)
//     BUZZER     : GPIO 12 → GPIO 12 (不变)
const int ECG_OUTPUT = 2;
const int ECG_LO_MINUS = 4;
const int ECG_LO_PLUS = 5;
const int BUZZER_PIN = 12;
const int RED_LED = 13;
const int BLUE_LED = 1;
const int BUFFER_SIZE = 1000;

// ==================== 数据结构定义 ====================

/**
 * @brief ECG数据处理工作区
 * 存储所有HRV计算所需的中间变量和状态
 */
struct workingDataContainer {
  long absoluteCount = 0;  // 总采样计数

  // 缓冲区变量
  long curVal = 0;
  int16_t hrData[100] = {0};
  int8_t buffPos = 0;

  // 移动平均
  int16_t windowSize = 99;  // 990ms，匹配 oldValuePos 的 99 跨度
  int16_t hrMovAvg[100] = {0};
  int8_t oldestValuePos = 1;
  long movAvgSum = 0;

  // 峰值检测
  int16_t ROI[60] = {0};
  int8_t ROIPos = 0;
  int8_t peakFlag = 0;
  long curPeak = 0;
  long curPeakEnd = 0;
  long lastPeak = 0;

  // 峰值验证
  int8_t initFlag = 0;
  int16_t lastRR = 0;
  int16_t curRR = 0;
  int16_t recent_RR[20] = {0};
  int16_t RRDiff[20] = {0};
  long RRSqDiff[20] = {0};
  int16_t RR_mean = 0;
  int16_t RR_sum = 0;
  int8_t RR_pos = 0;
  int16_t lower_threshold = 0;
  int16_t upper_threshold = 1;
  float rrMean = 0;

  // HRV输出指标
  int16_t nn20;
  int16_t nn50;
  float bpm;
  float ibi;
  float sdnn;
  float sdsd;
  float rmssd;
  float pnn20;
  float pnn50;
};

// ==================== 全局变量声明 ====================
// 这些变量在 ecg_processor.cpp 中定义,在其他文件中通过 extern 引用

extern struct workingDataContainer workingData;  // ECG处理工作区（R波检测、HRV计算中间状态）
extern boolean readyFlag;                        // 数据就绪标志（收集到≥20个RR间期）

// ECG信号处理相关变量
extern int largestVal;                           // R 波峰值（findMax 输出）
extern int16_t max_RR;                           // 最大RR间期(对应最小心率)
extern int16_t min_RR;                           // 最小RR间期(对应最大心率)
extern long rrDiff;                              // RR间期差值

// 调试和控制变量
extern int8_t Verbose;                         // 详细输出标志 (0=关闭, 1=开启)
extern bool DEBUG;                               // 调试模式标志
extern int8_t report_hr;                         // 报告的心率值
extern int8_t thresholding;                      // 阈值参数
extern float max_bpm;                            // 最大心率阈值 (默认180)
extern float min_bpm;                            // 最小心率阈值 (默认45)

// ==================== 诊断计数器 ====================
// 用于全链路健康报告，追踪 R 波验证各环节的拒绝原因

struct PeakRejectCounters {
  int ampReject;      // 门1: 振幅不足 (< R_PEAK_THRESHOLD_MIN)
  int motionReject;   // 门2: 运动伪影 (> medAmp * 3.0)
  int tpReject;       // 门3: T/P波 (< prevAmp * 0.5)
  int rrReject;       // 门4: RR范围超限
};

extern PeakRejectCounters rejCounters;
extern int diagPeakDetected;   // 5秒窗口内 QRS 完成的次数
extern int diagPeakAccepted;   // 5秒窗口内通过全部验证门的次数

// 自适应阈值内部状态（供健康报告使用）
extern int16_t ampSorted[8];
extern int8_t  ampBufCount;

// ==================== 跨模块共享变量声明 ====================
// 这些变量在 main.cpp 中定义，在此处声明以便 ecg_processor 访问
extern float _bpm;
extern float _ibi;
extern float _sdnn;
extern float _sdsd;
extern float _rmssd;
extern float _pnn20;
extern float _pnn50;

// ==================== 函数声明 ====================

/**
 * @brief 读取ECG传感器数据并预处理
 * @param data 工作数据容器引用
 */
void readSensors(struct workingDataContainer &data);

/**
 * @brief 检测R波峰值
 * @param data 工作数据容器引用
 */
void checkForPeak(struct workingDataContainer &data);

/**
 * @brief 验证峰值有效性
 * @param data 工作数据容器引用
 */
void validatePeak(struct workingDataContainer &data);

/**
 * @brief 更新峰值信息并触发HRV计算
 * @param data 工作数据容器引用
 */
void updatePeak(struct workingDataContainer &data);

/**
 * @brief 计算RR间期差异
 * @param data 工作数据容器引用
 */
void calcRRMeasures(struct workingDataContainer &data);

/**
 * @brief 计算所有HRV指标
 * @param data 工作数据容器引用
 */
void calcMeasures(struct workingDataContainer &data);

/**
 * @brief 初始化ECG处理器（设置RR范围、重置工作状态）
 */
void initECGProcessor();

/**
 * @brief 定时采样ECG信号（100Hz）
 */
void sampleECG();

/**
 * @brief 检测导联是否脱落
 * @return true=脱落, false=正常
 */
bool detectLeadOff();

/**
 * @brief 将 workingData 中的 HRV 指标同步到 main.cpp 的全局变量
 *
 * calcMeasures() 计算完成后调用，将 bpm/ibi/sdnn/sdsd/rmssd/pnn20/pnn50
 * 从 workingDataContainer 复制到 main.cpp 中对应的 extern 变量。
 */
void syncHRVToMainVariables();

/**
 * @brief 查找数组最大值（考虑削波情况）
 * @param arr 输入数组
 * @param arrLen 数组长度
 * @param data 工作数据容器引用
 * @return 修正后的峰值位置
 */
int findMax(int16_t arr[], int arrLen, struct workingDataContainer &data);

/**
 * @brief 计算浮点数组标准差
 * @param data 数据数组
 * @param dataLen 数据长度
 * @return 标准差
 */
float getStdFloat(int16_t data[], int16_t dataLen);

/**
 * @brief 计算整型数组平均值
 * @param data 数据数组
 * @param datalen 数据长度
 * @return 平均值
 */
float getMeanFloat(int16_t data[], int16_t datalen);

/**
 * @brief 计算长整型数组平均值
 * @param data 数据数组
 * @param datalen 数据长度
 * @return 平均值
 */
/**
 * @brief 建立数据映射范围
 * @param data 工作数据容器引用
 */

// ==================== 诊断函数 ====================

/**
 * @brief 重置5秒窗口诊断计数器
 */
void resetDiagCounters();

#endif // ECG_PROCESSOR_H
