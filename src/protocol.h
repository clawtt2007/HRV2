#pragma once

#include <cstdint>
#include <cstring>

// ╔══════════════════════════════════════════════════════════════╗
// ║        HRV2 二进制 BLE 通信协议 v2 — 数据包定义              ║
// ║        ESP32 端（发送方）协议头文件                           ║
// ╚══════════════════════════════════════════════════════════════╝
//
// 核心设计思想：
//   不再发送 "HRV,72.5,827,45.3,..." 这样人可以读的字符串，
//   改为把数值填进结构体，直接把结构体的内存字节发出去。
//   接收方（微信小程序）用 DataView 按相同偏移量读回数值。
//
// 字节序说明（重要！）：
//   ESP32 是 Little-Endian（小端序）架构。
//   多字节整数在内存中：低字节在前，高字节在后。
//   例如：uint16_t 值 725 的十六进制是 0x02D5，
//   在内存中是 [0xD5, 0x02]（低字节 0xD5 在前）。
//   小程序端 JavaScript DataView.getUint16(offset, true)
//   第二个参数 true 即指定小端序读取。
//
//   float 值不直接发送，全部改为 int × 倍数：
//     72.5 BPM → uint16_t(725) 即 bpm_x10
//     0.35    → uint8_t(35)   即 pnn50_x100
//   整数没有字节序歧义问题，且比浮点字符串省大量带宽。


// ╔══════════════════════════════════════════════════════════════╗
// ║  一、数据包类型枚举                                          ║
// ╚══════════════════════════════════════════════════════════════╝
//
// 每个 BLE Notify 包的第 1 个字节就是类型码。
// 接收方根据类型码路由到不同的解析函数。

enum class PktType : uint8_t {
    WAVE         = 0x01,  // ECG波形数据     周期 10Hz，每次发新采样点
    HRV_METRICS  = 0x02,  // HRV心率变异性指标 周期 1Hz
    STATUS_EVENT = 0x03,  // 设备状态变化     事件驱动（变了才发）
    FUSION_EVENT = 0x04,  // 双算法融合决策   事件驱动（变了才发）
};


// ╔══════════════════════════════════════════════════════════════╗
// ║  二、公共包头 (4 字节)                                       ║
// ╚══════════════════════════════════════════════════════════════╝
//
// 所有数据包都以此 4 字节开头。buildPacket() 函数自动负责填充。
//
//   Byte 0     Byte 1     Byte 2     Byte 3
// ┌──────────┬──────────┬──────────┬──────────┐
// │  type    │   seq    │ timestamp (u16le)  │
// │  包类型   │  序列号   │  相对毫秒(低16位)   │
// │  u8      │  u8      │  (低字节) (高字节)  │
// └──────────┴──────────┴──────────┴──────────┘
//
// 案例：
//   type=0x02(HRV), seq=0x05(第5包), ts=0x1234(4660ms)
//   包头字节序列：[0x02] [0x05] [0x34] [0x12]
//                              ↑ts低字节 ↑ts高字节
//
// 时间戳说明：
//   - 取 millis() 的低 16 位，约 65.5 秒回绕一次
//   - 接收方通过检测 ts 变小来判断回绕，自行累加高位
//   - 用途：计算传输延迟、波形时序对齐

struct __attribute__((packed)) PktHeader {
    uint8_t  type;       // 包类型 (PktType 枚举值)
    uint8_t  seq;        // 序列号 0~255，每种类型独立计数，每发一包 +1
    uint16_t timestamp;  // 时间戳 (ms)，millis() 低 16 位，小端序
};
// __attribute__((packed)) 告诉编译器：不要在字段之间插入填充字节。
// 不加的话编译器可能为对齐而插入空白，导致发送的字节布局和我们预期的不一致。
// sizeof(PktHeader) 严格等于 4 字节。


// ╔══════════════════════════════════════════════════════════════╗
// ║  三、HRV_METRICS 包 (type 0x02)                             ║
//
// 发送频率：每秒 1 次
// 总大小：4 (公共头) + 14 (payload) = 18 字节
//
//  完整 18 字节布局：
//   [0]type [1]seq [2-3]ts [4-5]bpm_x10 [6-7]ibi [8-9]sdnn_x10
//   [10-11]sdsd_x10 [12-13]rmssd_x10 [14]pnn20 [15]pnn50
//   [16]risk [17]mutation
//
//  实际案例（bpm=72.5, ibi=827ms, sdnn=45.3, sdsd=32.1, rmssd=38.7,
//            pnn20=35%, pnn50=12%, risk=8%, mutation=25→12.5%变化）：
//  字节序列（十进制）：
//    [2] [xx] [xx] [xx] [213,2] [59,3] [197,1] [65,1] [131,1]
//    [35] [12] [8] [25]
//
//  解析方法：
//    第一字节 = 0x02 → 类型 HRV_METRICS
//    Byte 4-5: uint16 LE 值 725 → 725/10 = 72.5 BPM
//    Byte 6-7: uint16 LE 值 827 → 直接使用，827ms
//    Byte 8-9: uint16 LE 值 453 → 453/10 = 45.3ms  (SDNN)
//    Byte 14:  uint8 值  35  → 35/100 = 0.35 = 35% (PNN20)
//    Byte 17:  uint8 值  25  → 25/2 = 12.5% (HRV突变幅度)
struct __attribute__((packed)) HRVMetricsPayload {
    // — 2 字节字段 (u16le) —
    // 案例：72.5 BPM → 72.5×10=725 → 存 uint16_t 725
    //       725 的十六进制 0x02D5 → 内存中 [0xD5, 0x02]
    uint16_t bpm_x10;        // 心率 (拍/分钟) × 10

    // 案例：827ms → 直接存 827（不会超过 65535ms，够用）
    uint16_t ibi;            // IBI 心跳间期 (ms)，毫秒

    // 案例：45.3ms → 45.3×10=453
    uint16_t sdnn_x10;       // SDNN (ms) × 10 — RR间期标准差
    uint16_t sdsd_x10;       // SDSD (ms) × 10 — 相邻RR差的标准差
    uint16_t rmssd_x10;      // RMSSD (ms) × 10 — 相邻RR差的均方根

    // — 1 字节字段 (u8) —
    // 案例：0.35 → 0.35×100=35 → 存 35
    //       35 < 255，一个字节完全够用
    uint8_t  pnn20_x100;     // PNN20 × 100 — 相邻RR差>20ms的百分比(例:35=35%)
    uint8_t  pnn50_x100;     // PNN50 × 100 — 相邻RR差>50ms的百分比

    // 案例：AI 输出风险 0.08 → 0.08×100=8 → 存 8
    //       风险值 0~1，×100 后 0~100，一个字节有余
    uint8_t  risk_x100;      // AI 综合风险值 × 100 (范围 0~100)
    uint8_t  mutation_x2;    // HRV突变幅度 x2 (0~200, 0.5%精度)
};
// sizeof(HRVMetricsPayload) = 14 字节


// ╔══════════════════════════════════════════════════════════════╗
// ║  四、STATUS_EVENT 包 (type 0x03)                            ║
// ╚══════════════════════════════════════════════════════════════╝
//
// 发送时机：仅在状态发生变化时发送（事件驱动，不是每秒都发）
// 总大小：4 (公共头) + 3 (payload) = 7 字节
//
//  完整 7 字节布局：
//   [0]type [1]seq [2-3]ts [4]flags [5-6]baseline_sdnn_x10
//

//  核心技巧 — 位域 (bitfield)：
//    flags 这一个字节打包了 3 个独立信息，逐位解读：
//
//    bit 7  6  5  4  3  2  1  0
//         ────── 保留 ─────  ─┬─ ─┬─ ─┬───
//                            rest lead ready
//                           (1bit)(1bit)(1bit)
//
//  案例 1：设备就绪、电极正常、静息
//    ready=1, lead_off=0, is_rest=1
//    → flags = 0b00000101 = 0x05
//
//  案例 2：设备就绪、电极脱落、静息
//    ready=1, lead_off=1, is_rest=1
//    → flags = 0b00000111 = 0x07
//
//  案例 3：就绪、正常、运动状态
//    ready=1, lead_off=0, is_rest=0
//    → flags = 0b00000001 = 0x01
//
//  小程序端解析方法：
//    const ready   = !!(flags & 0x01);  // 取 bit 0
//    const leadOff = !!(flags & 0x02);  // 取 bit 1
//    const isRest  = !!(flags & 0x04);  // 取 bit 2
struct __attribute__((packed)) StatusEventPayload {
    uint8_t  flags;             // 状态位域（逐位含义见下方 buildStatusFlags 函数）
    uint16_t baseline_sdnn_x10; // HRV 基线 SDNN × 10 (例: 453 = 45.3ms)
};
// sizeof(StatusEventPayload) = 3 字节


// ╔══════════════════════════════════════════════════════════════╗
// ║  五、枚举码表                                                ║
// ╚══════════════════════════════════════════════════════════════╝
//
// 设计出发点：以前融合结果发的是长字符串，如
//   "🔴 RED ALERT: AI detected high risk! Seek medical attention!"
//   约 60 字节（含中英文），带宽浪费大。
// 现在改为发 1 字节数字码，小程序端根据码值映射显示对应文本。
// 好处：省带宽（60 字节 → 1 字节），且小程序端方便做多语言。

// — AI 分析结果码 —
// 对应 AIPrediction 中的分析结论
enum class AIResultCode : uint8_t {
    
    NORMAL          = 0,  // AI判断心电图正常 (NORM > 60%)
    HIGH_MI_HYP     = 1,  // AI发现高风险：心梗(MI)或心肌肥厚(HYP)概率 > 30%
    CD_STTC_WARNING = 2,  // AI警告：传导障碍(CD)或ST-T改变(STTC)概率 > 35%
    UNCERTAIN       = 3,  // AI不确定：概率分布不明确，保守标记
    NOT_AVAILABLE   = 4,  // AI模型未就绪或推理失败
};

// — HRV 分析结果码 —
// 对应 HRVAlert 中的分析结论
enum class HRVResultCode : uint8_t {
    NORMAL               = 0,  // HRV正常：SDNN突变幅度 < 40%
    MILD_MUTATION        = 1,  // 中度突变：SDNN下降 40~70%，持续 ≥ 60秒
    SIGNIFICANT_MUTATION = 2,  // 显著突变：SDNN下降 > 70%，持续 ≥ 30秒
    ABSOLUTE_LOW         = 3,  // 绝对低值：SDNN < 25ms，立即红色预警
    BASELINE_INIT        = 4,  // 基线采集中（前3分钟），HRV预警暂不可用
};

// — 综合建议码 —
// 由 fuseDecisions() 根据 AI+HRV+运动状态 综合判断后给出
enum class RecCode : uint8_t {
    ALL_NORMAL       = 0,  // 一切正常，无需特殊处理
    REST_RECOMMENDED  = 1,  // 建议休息（AI正常但HRV异常）
    REDUCE_EXERCISE   = 2,  // 建议降低运动强度（运动中HRV轻度异常）
    STOP_EXERCISE     = 3,  // 立即停止运动（运动中HRV严重异常）
    CHECK_NOW         = 4,  // 立即停止并检查（AI发现严重问题）
    HIGH_RISK         = 5,  // 高风险，建议就医（静息态AI发现严重问题）
    MONITOR           = 6,  // 持续监测中（突变条件触发但持续时间不足）
    LEAD_OFF          = 7,  // 导联脱落，检查电极连接
};


// ╔══════════════════════════════════════════════════════════════╗
// ║  六、FUSION_EVENT 包 (type 0x04)                            ║
//
// 发送时机：仅在融合决策结果变化时发送（事件驱动）
// 总大小：4 (公共头) + 7 (payload) = 11 字节
//
//  完整 11 字节布局：
//   [0]type [1]seq [2-3]ts [4]alert_level [5]state
//   [6]ai_alert [7]ai_code [8]hrv_alert [9]hrv_code [10]rec_code
//
//  案例（静息态，AI发现高风险，建议就医）：
//    Byte  4: 0x02 (final_alert=2 红色)
//    Byte  5: 0x00 (state=0 REST 静息)
//    Byte  6: 0x02 (ai_alert=2 红色)
//    Byte  7: 0x01 (ai_code=HIGH_MI_HYP)
//    Byte  8: 0x00 (hrv_alert=0 正常)
//    Byte  9: 0x00 (hrv_code=NORMAL)
//    Byte 10: 0x05 (rec_code=HIGH_RISK)
//    → 11 字节完成传输
//    旧文本方式：约 120 字节 → 11 字节，节省 91%
struct __attribute__((packed)) FusionEventPayload {
    uint8_t alert_level;     // 融合最终警报级别: 0=正常 1=黄色 2=红色
    uint8_t state;           // 运动状态: 0=REST(静息) 1=EXERCISE(运动)
    uint8_t ai_alert_level;  // AI判定的警报级别 (0/1/2)
    uint8_t ai_result_code;  // AI 结果码（AIResultCode 枚举值）
    uint8_t hrv_alert_level; // HRV判定的警报级别 (0/1/2)
    uint8_t hrv_result_code; // HRV 结果码（HRVResultCode 枚举值）
    uint8_t rec_code;        // 综合建议码（RecCode 枚举值）
};
// sizeof(FusionEventPayload) = 7 字节

// ╔══════════════════════════════════════════════════════════════╗
// ║  七、WAVE 波形包 (type 0x01) — 无独立结构体                  ║
// ╚══════════════════════════════════════════════════════════════╝
//
// WAVE 包是可变长度的（采样点数量可变），所以不用固定结构体，
// 而是在 sendWaveformData() 中手动拼接 buffer。
//
// 布局：
//   [0]type [1]seq [2-3]ts [4]count [5-6]val0 [7-8]val1 ...
//
// 案例（count=3，3个采样点: 2048, 2050, 2052）：
//   Byte 0: 0x01  (WAVE类型)
//   Byte 1: 0x0A  (第10包)
//   Byte 2-3: ts
//   Byte 4: 0x03  (count=3)
//   Byte 5-6: [0x00, 0x08]  → int16 LE = 0x0800 = 2048
//   Byte 7-8: [0x02, 0x08]  → int16 LE = 0x0802 = 2050
//   Byte 9-10:[0x04, 0x08]  → int16 LE = 0x0804 = 2052
//   总计: 4 + 1 + 3×2 = 11 字节
//
// 实际运行时每 100ms 发一包，包含 10 个新采样点（100Hz采样率）。
// 典型大小: 4 + 1 + 10×2 = 25 字节。


// ╔══════════════════════════════════════════════════════════════╗
// ║  八、辅助函数                                                ║
// ╚══════════════════════════════════════════════════════════════╝

/**
 * 打包函数 — 把公共头 + payload 拼接到 buffer 中
 *
 * @param buf         输出缓冲区 (uint8_t 数组，由调用方分配)
 * @param type        包类型 (PktType 枚举)
 * @param seq         序列号 (0~255，每种类型独立递增)
 * @param payload     数据载荷指针 (指向结构体或字节序列)
 * @param payload_len 载荷长度 (字节数)
 * @return            写入的总字节数 = 4 + payload_len
 *
 * 使用示例：
 *   HRVMetricsPayload p;
 *   p.bpm_x10 = 725;
 *   p.ibi = 827;
 *   // ... 填充其他字段 ...
 *   uint8_t buf[32];
 *   size_t len = buildPacket(buf, PktType::HRV_METRICS, hrvSeq++, &p, sizeof(p));
 *   // buf 中前 len 个字节现在就是完整的二进制 HRV 包
 *   pCharacteristic->setValue(buf, len);
 *   pCharacteristic->notify();
 *
 * 等价于手动执行：
 *   buf[0] = 0x02;        // type = HRV_METRICS
 *   buf[1] = seq;          // 当前序列号
 *   buf[2] = ts & 0xFF;   // 时间戳低字节
 *   buf[3] = (ts >> 8);   // 时间戳高字节
 *   memcpy(buf + 4, &p, 14);  // 把 HRVMetricsPayload 的 14 字节原样拷过去
 *   返回 18;
 */
inline size_t buildPacket(uint8_t* buf, PktType type, uint8_t seq,
                          const void* payload, size_t payload_len) {
    buf[0] = static_cast<uint8_t>(type);
    buf[1] = seq;
    // 取 millis() 的低 16 位，高 16 位丢弃（65秒后回绕）
    uint16_t ts = static_cast<uint16_t>(millis() & 0xFFFF);
    // 小端序写入：低字节在前
    buf[2] = ts & 0xFF;        // 低 8 位
    buf[3] = (ts >> 8) & 0xFF; // 高 8 位
    // 把 payload 结构体的内存字节直接拷贝到 buffer
    if (payload && payload_len > 0) {
        memcpy(buf + 4, payload, payload_len);
    }
    return 4 + payload_len;
}

/**
 * 构建 STATUS_EVENT 的 flags 位域字节
 *
 * @param ready       系统是否就绪 (readyFlag)
 * @param lead_off    是否导联脱落
 * @param is_rest     是否静息状态
 * @return            打包好的 flags 字节
 *
 * 位布局：
 *   bit 0: ready       (0=未就绪, 1=就绪)
 *   bit 1: lead_off    (0=正常,   1=脱落)
 *   bit 2: is_rest     (0=运动,   1=静息)
 *   bit 3-7: 保留 (目前为 0)
 *
 * 示例：
 *   buildStatusFlags(true, false, true)
 *   → ready=1, lead_off=0, is_rest=1
 *   → 二进制: 0b00000101 = 0x05
 *
 *   buildStatusFlags(false, true, true)
 *   → ready=0, lead_off=1, is_rest=1
 *   → 二进制: 0b00000110 = 0x06
 *
 *   buildStatusFlags(true, false, false)
 *   → ready=1, lead_off=0, is_rest=0
 *   → 二进制: 0b00000001 = 0x01
 */
inline uint8_t buildStatusFlags(bool ready, bool lead_off, bool is_rest) {
    uint8_t f = 0;
    if (ready)        f |= 0x01;
    if (lead_off)     f |= 0x02;
    if (is_rest)      f |= 0x04;
    return f;
}

/**
 * 数值钳位辅助函数
 *
 * 发送前把 float×倍数 的结果钳制在目标类型的合法范围内，
 * 防止极端值导致溢出或负数被当作大正数（无符号类型）。
 *
 * 示例：
 *   clampU16(725)       → 725   (正常范围)
 *   clampU16(-100)      → 0     (负数钳制为 0)
 *   clampU16(99999)     → 65535 (溢出钳制为最大值)
 *   clampU8(35)         → 35    (正常)
 *   clampU8(300)        → 255   (超过 255，钳制)
 *   clampI16(-40000)    → -32768 (超过 int16 最小值)
 */

inline int16_t clampI16(int32_t v) {
    if (v > 32767)  return 32767;   // int16_t 最大值: 0x7FFF
    if (v < -32768) return -32768;  // int16_t 最小值: 0x8000
    return static_cast<int16_t>(v);
}

inline uint16_t clampU16(int32_t v) {
    if (v > 65535) return 65535;    // uint16_t 最大值: 0xFFFF
    if (v < 0)     return 0;
    return static_cast<uint16_t>(v);
}

inline uint8_t clampU8(int32_t v) {
    if (v > 255)   return 255;      // uint8_t 最大值: 0xFF
    if (v < 0)     return 0;
    return static_cast<uint8_t>(v);
}
