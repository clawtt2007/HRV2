# HRV2 BLE 通信协议 (v2 — 二进制协议)

本文档整理 ESP32 设备向手机端（微信小程序）发送的全部 BLE 数据，供 UI 设计参考。

---

## 基本信息

| 项目 | 值 |
|------|-----|
| 设备名称 | `ESP32_ECG_Monitor` |
| Service UUID | `4fafc201-1fb5-459e-8fcc-c5c9c331914b` |
| MTU | 185 字节（无需分片） |
| 字节序 | Little-Endian（与 ESP32 原生一致，JavaScript DataView 默认 LE） |

---

## 特征值总览

| 特征值 | UUID | 模式 | 内容 |
|--------|------|------|------|
| HRV Characteristic | `beb5483e-36e1-4688-b7f5-ea07361b26a8` | 周期 1 Hz | HRV指标 (type 0x02) |
| Waveform Characteristic | `a8b9c7d4-5e6f-7a8b-9c0d-e1f2a3b4c5d6` | 周期 10 Hz | ECG波形 (type 0x01) |
| Status Characteristic | `c6d7e8f9-a0b1-c2d3-e4f5-a6b7c8d9e0f1` | **事件驱动** | 状态变化 (0x03) / 融合决策 (0x04) |

---

## 公共包头 (4 字节)

每个 BLE Notify 数据包均以此 4 字节开头：

| 偏移 | 大小 | 类型 | 字段 | 说明 |
|------|------|------|------|------|
| 0 | 1 | u8 | type | 包类型: 0x01=WAVE, 0x02=HRV, 0x03=STATUS, 0x04=FUSION |
| 1 | 1 | u8 | seq | 序列号 0-255 循环，用于丢包检测 |
| 2 | 2 | u16le | timestamp | 相对时间戳 (ms)，取 `millis()` 低16位，约65秒循环 |

---

## 包类型 0x01 — WAVE (ECG波形)

**发送频率**: 10 Hz（每100ms）
**包大小**: 4 (header) + 1 + N×2 = 5 + 2N 字节（典型 N=10 → 25 字节）

| 偏移 | 大小 | 类型 | 字段 | 说明 |
|------|------|------|------|------|
| 4 | 1 | u8 | count | 本包包含的采样点数（通常为 10） |
| 5 | count×2 | i16le[] | values | ADC 采样值，每个 2 字节有符号整数 |

> 每次仅发送**上次截止后新产生的采样点**（100Hz采样率下每100ms产生10个点），不重复发送。小程序端可连续拼接得到完整波形。

**小程序解析示例** (JS):
```js
const buf = new DataView(value); // value 为 ArrayBuffer
const type = buf.getUint8(0);
const seq  = buf.getUint8(1);
const ts   = buf.getUint16(2, true);  // little-endian
if (type === 0x01) {
  const count = buf.getUint8(4);
  const points = [];
  for (let i = 0; i < count; i++) {
    points.push(buf.getInt16(5 + i * 2, true));
  }
}
```

---

## 包类型 0x02 — HRV_METRICS (心率变异性指标)

**发送频率**: 1 Hz（每秒）
**包大小**: 4 (header) + 14 (payload) = 18 字节

| 偏移 | 大小 | 类型 | 字段 | 取值 |
|------|------|------|------|------|
| 4 | 2 | u16le | bpm_x10 | BPM × 10（如 725 = 72.5 BPM） |
| 6 | 2 | u16le | ibi | IBI 心跳间期（ms，如 827） |
| 8 | 2 | u16le | sdnn_x10 | SDNN × 10（如 453 = 45.3 ms） |
| 10 | 2 | u16le | sdsd_x10 | SDSD × 10 |
| 12 | 2 | u16le | rmssd_x10 | RMSSD × 10 |
| 14 | 1 | u8 | pnn20_x100 | PNN20 × 100（如 35 = 0.35 = 35%） |
| 15 | 1 | u8 | pnn50_x100 | PNN50 × 100 |
| 16 | 1 | u8 | risk_x100 | AI 综合风险值 × 100（如 8 = 0.08） |
| 17 | 1 | u8 | alert_level | 综合警报级别: 0=正常, 1=黄色, 2=红色 |

**小程序解析示例**:
```js
const bpm = buf.getUint16(4, true) / 10.0;
const ibi = buf.getUint16(6, true);
const sdnn = buf.getUint16(8, true) / 10.0;
const pnn50 = buf.getUint8(15) / 100.0;
const risk = buf.getUint8(16) / 100.0;
const alert = buf.getUint8(17);
```

---

## 包类型 0x03 — STATUS_EVENT (设备状态事件)

**发送时机**: **事件驱动** — 仅在状态变化时发送（就绪、导联、静息/运动、警报级别变化）
**包大小**: 4 (header) + 3 (payload) = 7 字节

### Flags 位域 (1 字节)

```
bit 0:   ready      (1 = READY)
bit 1:   lead_off   (1 = LEAD_OFF)
bit 2:   is_rest    (1 = REST, 0 = EXERCISE)
bit 3-4: alert_level (0 = 正常, 1 = 黄色, 2 = 红色)
bit 5-7: reserved
```

### Payload

| 偏移 | 大小 | 类型 | 字段 | 说明 |
|------|------|------|------|------|
| 4 | 1 | u8 | flags | 状态位域（见上） |
| 5 | 2 | u16le | baseline_sdnn_x10 | HRV基线 SDNN × 10 |

**小程序解析示例**:
```js
const flags = buf.getUint8(4);
const ready = !!(flags & 0x01);
const leadOff = !!(flags & 0x02);
const isRest = !!(flags & 0x04);
const alertLevel = (flags >> 3) & 0x03;
const baseline = buf.getUint16(5, true) / 10.0;
```

---

## 包类型 0x04 — FUSION_EVENT (双算法融合决策)

**发送时机**: **事件驱动** — 仅在 alert_level、运动状态或结果代码变化时发送
**包大小**: 4 (header) + 5 (payload) = 9 字节

| 偏移 | 大小 | 类型 | 字段 | 说明 |
|------|------|------|------|------|
| 4 | 1 | u8 | alert_level | 综合警报级别: 0/1/2 |
| 5 | 1 | u8 | state | 0 = REST, 1 = EXERCISE |
| 6 | 1 | u8 | ai_result_code | AI 分析结果码（见下表） |
| 7 | 1 | u8 | hrv_result_code | HRV 分析结果码（见下表） |
| 8 | 1 | u8 | rec_code | 建议码（见下表） |

---

## 枚举码表

### AI 结果码 (ai_result_code)

| 值 | 含义 | 显示文本（小程序端映射） |
|----|------|-------------------------|
| 0 | NORMAL | 心电图正常 |
| 1 | HIGH_MI_HYP | 高风险：心肌梗死/心肌肥厚概率偏高 |
| 2 | CD_STTC_WARNING | 警告：ST-T改变/传导障碍 |
| 3 | UNCERTAIN | 注意：不确定模式，建议关注 |
| 4 | NOT_AVAILABLE | AI 模型未就绪 |

### HRV 结果码 (hrv_result_code)

| 值 | 含义 | 显示文本 |
|----|------|---------|
| 0 | NORMAL | HRV 模式正常 |
| 1 | MILD_MUTATION | 中度 SDNN 下降 |
| 2 | SIGNIFICANT_MUTATION | 严重 SDNN 下降 |
| 3 | ABSOLUTE_LOW | SDNN 过低 |
| 4 | BASELINE_INIT | 基线采集中 |

### 建议码 (rec_code)

| 值 | 含义 | 显示文本 |
|----|------|---------|
| 0 | ALL_NORMAL | 所有指标正常 |
| 1 | REST_RECOMMENDED | 建议休息 |
| 2 | REDUCE_EXERCISE | 建议降低运动强度 |
| 3 | STOP_EXERCISE | 请立即停止运动 |
| 4 | CHECK_NOW | 请立即停止并检查 |
| 5 | HIGH_RISK | 高风险，请就医 |
| 6 | MONITOR | 请持续监测 |
| 7 | LEAD_OFF | 请检查电极连接 |

---

## 数据流时序

```
时间轴 →

每 100ms:  [WAVE (0x01)]  ────────── 10 Hz (周期性)
每 1000ms: [HRV  (0x02)]  ────────── 1 Hz  (周期性)
状态变化:    [STATUS (0x03)] ──────── 事件驱动
决策变化:    [FUSION (0x04)] ──────── 事件驱动
```

### 状态变化触发条件

- **STATUS_EVENT** 发送时机：
  - 系统就绪状态变化 (readyFlag 翻转)
  - 导联脱落/恢复
  - 静息/运动状态切换
  - 警报级别变化（0↔1↔2）
  - HRV 基线 SDNN 显著变化（≥ 0.2ms）

- **FUSION_EVENT** 发送时机：
  - 融合警报级别变化
  - 运动状态切换（REST↔EXERCISE）
  - AI 结果码或 HRV 结果码变化
  - 建议码变化

---

## UI 设计建议

### 1. 实时波形区
- 数据源：`WAVE` 包 (type 0x01, Waveform Characteristic)
- 连续追加采样点，根据 seq 检测丢包并插值
- 采样率 100Hz，每 100ms 收到约 10 个新点

### 2. 核心指标卡片
- 数据源：`HRV_METRICS` 包 (type 0x02, HRV Characteristic)
- 重点展示：BPM、SDNN、RMSSD、AI 风险值
- 警报级别决定卡片边框/背景色

### 3. 状态栏 / 预警横幅
- 数据源：`STATUS_EVENT` (type 0x03) + `FUSION_EVENT` (type 0x04)
- 保存最后收到的状态，对应更新 UI
- 根据 alert_level 显示绿 / 黄 / 红三级预警色
- 根据 rec_code 显示对应中文建议文本
- 显示电极连接状态、运动状态标识

### 4. 电极脱落提醒
- 收到 STATUS_EVENT 且 `lead_off` 位为 1 时触发
- 全屏弹窗提示用户检查电极

### 5. 小程序端初始化建议

```js
// 1. 连接后请求最大 MTU
wx.setBLEMTU({ deviceId, mtu: 185 });

// 2. 订阅三个特征值的 notify
wx.notifyBLECharacteristicValueChange({ ... });

// 3. 收到数据后按 type 路由
wx.onBLECharacteristicValueChange((res) => {
  const buf = new DataView(res.value);
  const type = buf.getUint8(0);
  switch (type) {
    case 0x01: handleWaveform(buf); break;
    case 0x02: handleHRV(buf); break;
    case 0x03: handleStatus(buf); break;
    case 0x04: handleFusion(buf); break;
  }
});
```
