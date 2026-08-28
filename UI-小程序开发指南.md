# HRV2 微信小程序 BLE 开发指南

本文档指导小程序开发人员如何连接 ESP32 设备、接收二进制 BLE 数据并正确解析。

---

## 目录

1. [设备信息](#1-设备信息)
2. [连接流程](#2-连接流程)
3. [数据包总览](#3-数据包总览)
4. [解析公共包头](#4-解析公共包头)
5. [解析 WAVE 波形包](#5-解析-wave-波形包)
6. [解析 HRV 指标包](#6-解析-hrv-指标包)
7. [解析 STATUS 状态事件](#7-解析-status-状态事件)
8. [解析 FUSION 融合决策事件](#8-解析-fusion-融合决策事件)
9. [枚举码映射表](#9-枚举码映射表)
10. [波形绘制指南](#10-波形绘制指南)
11. [状态管理](#11-状态管理)
12. [完整代码参考](#12-完整代码参考)

---

## 1. 设备信息

| 项目 | 值 |
|------|-----|
| 设备名 | `ESP32_ECG_Monitor` |
| Service UUID | `4fafc201-1fb5-459e-8fcc-c5c9c331914b` |

### 三个特征值 UUID

```js
const HRV_CHAR_UUID      = 'beb5483e-36e1-4688-b7f5-ea07361b26a8';  // HRV指标
const WAVEFORM_CHAR_UUID = 'a8b9c7d4-5e6f-7a8b-9c0d-e1f2a3b4c5d6';  // 波形数据
const STATUS_CHAR_UUID   = 'c6d7e8f9-a0b1-c2d3-e4f5-a6b7c8d9e0f1';  // 状态+融合
```

---

## 2. 连接流程

```js
// 1. 搜索设备
wx.startBluetoothDevicesDiscovery({
  services: ['4fafc201-1fb5-459e-8fcc-c5c9c331914b']
});

// 2. 监听发现设备
wx.onBluetoothDeviceFound((res) => {
  const device = res.devices.find(d => d.name === 'ESP32_ECG_Monitor');
  if (device) {
    wx.stopBluetoothDevicesDiscovery();
    connectDevice(device.deviceId);
  }
});

// 3. 连接设备
function connectDevice(deviceId) {
  wx.createBLEConnection({ deviceId }).then(() => {
    // 4. 请求最大 MTU，避免数据分片（重要！）
    return wx.setBLEMTU({ deviceId, mtu: 185 });
  }).then(() => {
    // 5. 获取服务
    return wx.getBLEDeviceServices({ deviceId });
  }).then((res) => {
    // 6. 订阅三个特征值的 notify
    return Promise.all([
      wx.notifyBLECharacteristicValueChange({
        deviceId,
        serviceId: '4fafc201-1fb5-459e-8fcc-c5c9c331914b',
        characteristicId: HRV_CHAR_UUID,
        state: true
      }),
      wx.notifyBLECharacteristicValueChange({
        deviceId,
        serviceId: '4fafc201-1fb5-459e-8fcc-c5c9c331914b',
        characteristicId: WAVEFORM_CHAR_UUID,
        state: true
      }),
      wx.notifyBLECharacteristicValueChange({
        deviceId,
        serviceId: '4fafc201-1fb5-459e-8fcc-c5c9c331914b',
        characteristicId: STATUS_CHAR_UUID,
        state: true
      })
    ]);
  });
}

// 7. 监听数据通知
wx.onBLECharacteristicValueChange((res) => {
  const buf = new DataView(res.value);      // res.value 是 ArrayBuffer
  const type = buf.getUint8(0);            // 第一个字节是包类型
  switch (type) {
    case 0x01: handleWaveform(buf); break;
    case 0x02: handleHRVMetrics(buf); break;
    case 0x03: handleStatusEvent(buf); break;
    case 0x04: handleFusionEvent(buf); break;
  }
});
```

---

## 3. 数据包总览

每个 BLE 通知包都是一个二进制数据块，由 **4 字节公共头 + 可变长 payload** 组成。

```
Byte 0     Byte 1     Byte 2-3     Byte 4...N
[type]     [seq]      [timestamp]  [payload data]
 u8         u8         u16le        ...
```

### 四种包类型

| type | 名称 | 特征值 | 频率 | payload 大小 | 总大小 |
|------|------|--------|------|-------------|--------|
| `0x01` | WAVE | Waveform | 10 Hz | 1 + N×2 | 5 + 2N |
| `0x02` | HRV_METRICS | HRV | 1 Hz | 14 字节 | 18 字节 |
| `0x03` | STATUS_EVENT | Status | 事件驱动 | 3 字节 | 7 字节 |
| `0x04` | FUSION_EVENT | Status | 事件驱动 | 7 字节 | 11 字节 |

### 各包职责划分

| 包 | 职责 | 典型内容 |
|----|------|----------|
| HRV_METRICS | **纯指标** — 连续变化的生理数值 | 心率、SDNN、突变幅度 |
| STATUS_EVENT | **设备状态** — 连接/电极状态 | 就绪、脱落、静息/运动 |
| FUSION_EVENT | **决策输出** — AI+HRV融合判断 | 三级警报级别、原因码、建议码 |

> **设计原则**：同一信息只在一个包中出现，避免重复。

### 字节序说明

所有多字节整数采用 **Little-Endian（小端序）**。

> 小端序 = 低字节在前。例如十进制 `725`，十六进制是 `0x02D5`，小端序存储为 `[0xD5, 0x02]`。
> JavaScript `DataView` 的 `getUint16(offset, true)` 中 `true` 即表示小端序。

---

## 4. 解析公共包头

```js
function parseHeader(buf) {
  return {
    type:      buf.getUint8(0),             // 包类型: 1-4
    seq:       buf.getUint8(1),             // 序列号 0-255，循环
    timestamp: buf.getUint16(2, true),      // 相对毫秒，65秒循环
  };
}
```

### 序列号的使用

```js
let lastSeq = { 0x01: -1, 0x02: -1, 0x03: -1, 0x04: -1 };

function checkLostPackets(type, seq) {
  if (lastSeq[type] >= 0) {
    const expected = (lastSeq[type] + 1) & 0xFF;
    if (seq !== expected) {
      const lost = (seq - expected + 256) % 256;
      console.warn(`包类型 ${type}: 丢失 ${lost} 个包 (期望 ${expected}, 收到 ${seq})`);
    }
  }
  lastSeq[type] = seq;
}
```

### 时间戳的使用

```js
let timeBase = 0;
let lastRawTs = 0;

function resolveTimestamp(rawTs) {
  // 检测 65 秒循环回绕
  if (rawTs < lastRawTs) {
    timeBase += 65536;
  }
  lastRawTs = rawTs;
  return timeBase + rawTs;  // 连续毫秒时间
}
```

---

## 5. 解析 WAVE 波形包 (type 0x01)

### 包结构

```
Offset Size Type   Field
0      1    u8     type = 0x01
1      1    u8     seq
2      2    u16le  timestamp (ms)
4      1    u8     count         ← 本包采样点数量
5      2    i16le  values[0]     ← 第1个采样点 (ADC值)
7      2    i16le  values[1]
...    2    i16le  values[N-1]
```

### 解析代码

```js
function handleWaveform(buf) {
  const header = parseHeader(buf);
  checkLostPackets(0x01, header.seq);

  const count = buf.getUint8(4);
  const points = [];
  for (let i = 0; i < count; i++) {
    points.push(buf.getInt16(5 + i * 2, true));  // 有符号16位整数
  }

  // 追加到波形缓冲区
  appendWavePoints(points, header.seq);

  // 更新时间戳（用于延迟估算，可选）
  updateWaveTimestamp(resolveTimestamp(header.timestamp));
}
```

### 波形缓冲区管理

```js
const MAX_WAVE_POINTS = 3000;  // 保留最近 30 秒波形 (100Hz × 30s)

let waveData = [];       // [{value, seq}] 或简单存 value

function appendWavePoints(points, seq) {
  for (const val of points) {
    waveData.push(val);
  }
  // 超过上限裁掉旧数据
  if (waveData.length > MAX_WAVE_POINTS) {
    waveData = waveData.slice(waveData.length - MAX_WAVE_POINTS);
  }

  // 如果丢包，可以插入 NaN 或线性插值
}
```

### 丢包补偿

```js
function appendWavePoints(points, seq, lastSeq) {
  if (lastSeq >= 0) {
    const expectedSeq = (lastSeq + 1) & 0xFF;
    if (seq !== expectedSeq) {
      const lostPacks = (seq - expectedSeq + 256) % 256;
      const lostPoints = lostPacks * 10;  // 每包10个点
      for (let i = 0; i < lostPoints; i++) {
        waveData.push(NaN);  // 占位，绘图时跳过或插值
      }
    }
  }
  for (const val of points) {
    waveData.push(val);
  }
}
```

---

## 6. 解析 HRV 指标包 (type 0x02)

### 包结构

```
Offset Size Type   Field            说明
0      1    u8     type = 0x02
1      1    u8     seq
2      2    u16le  timestamp
4      2    u16le  bpm_x10          BPM × 10（÷10 得真实值）
6      2    u16le  ibi              心跳间期 (ms)
8      2    u16le  sdnn_x10         SDNN × 10
10     2    u16le  sdsd_x10         SDSD × 10
12     2    u16le  rmssd_x10        RMSSD × 10
14     1    u8     pnn20_x100       PNN20 × 100
15     1    u8     pnn50_x100       PNN50 × 100
16     1    u8     risk_x100        AI风险值 × 100
17     1    u8     mutation_x2      HRV突变幅度 × 2（÷2 得百分比）
```

> **注意**：HRV_METRICS 只含连续变化的生理指标，不含警报级别。
> 警报级别（AI判定的、HRV判定的、融合后最终的）统一在 FUSION_EVENT 中获取。

### mutation_x2 说明

| 原始值 | 含义 | 示例 |
|--------|------|------|
| 0 | SDNN 无下降 | 当前SDNN ≥ 基线SDNN |
| 80 | 下降 40%（黄色阈值） | 40×2=80 |
| 140 | 下降 70%（红色阈值） | 70×2=140 |
| 200 | 下降 100% | 100×2=200（最大值） |

精度为 0.5%，足以满足 UI 显示需求。

### 解析代码

```js
function handleHRVMetrics(buf) {
  const header = parseHeader(buf);
  checkLostPackets(0x02, header.seq);

  const data = {
    bpm:          buf.getUint16(4, true) / 10.0,      // 如 725 → 72.5
    ibi:          buf.getUint16(6, true),              // 827 ms
    sdnn:         buf.getUint16(8, true) / 10.0,       // 如 453 → 45.3
    sdsd:         buf.getUint16(10, true) / 10.0,
    rmssd:        buf.getUint16(12, true) / 10.0,
    pnn20:        buf.getUint8(14) / 100.0,            // 如 35 → 0.35 = 35%
    pnn50:        buf.getUint8(15) / 100.0,
    healthRisk:   buf.getUint8(16) / 100.0,            // 如 8 → 0.08
    mutation:     buf.getUint8(17) / 2.0,              // 如 80 → 40%
    timestamp:    resolveTimestamp(header.timestamp),
  };

  // 更新界面
  updateHRVDisplay(data);
}
```

### 界面更新示例

```js
function updateHRVDisplay(data) {
  this.setData({
    'hrv.bpm':        data.bpm.toFixed(1),
    'hrv.ibi':        data.ibi.toFixed(0),
    'hrv.sdnn':       data.sdnn.toFixed(1),
    'hrv.rmssd':      data.rmssd.toFixed(1),
    'hrv.pnn50':      (data.pnn50 * 100).toFixed(0) + '%',
    'hrv.healthRisk': (data.healthRisk * 100).toFixed(0) + '%',
    'hrv.mutation':   data.mutation.toFixed(1) + '%',
  });
}
```

---

## 7. 解析 STATUS 状态事件 (type 0x03)

**重要**：此包是事件驱动，仅在状态变化时收到。需要**保持最后收到的值**作为当前状态。

### 包结构

```
Offset Size Type   Field
0      1    u8     type = 0x03
1      1    u8     seq
2      2    u16le  timestamp
4      1    u8     flags         ← 位域（逐位解读）
5      2    u16le  baseline_x10  ← HRV基线 SDNN × 10
```

### Flags 位域解读

```
bit 0:   ready       (1 = 系统就绪)
bit 1:   lead_off    (1 = 导联脱落)
bit 2:   is_rest     (1 = 静息, 0 = 运动)
bit 3-7: 保留 (目前为 0)
```

### 解析代码

```js
function handleStatusEvent(buf) {
  const header = parseHeader(buf);
  checkLostPackets(0x03, header.seq);

  const flags = buf.getUint8(4);

  const status = {
    ready:      !!(flags & 0x01),       // bit 0
    leadOff:    !!(flags & 0x02),       // bit 1
    isRest:     !!(flags & 0x04),       // bit 2
    baselineSDNN: buf.getUint16(5, true) / 10.0,
    timestamp: resolveTimestamp(header.timestamp),
  };

  // 保存为当前状态（事件驱动，需持久化）
  currentStatus = status;

  updateStatusDisplay(status);

  // 导联脱落特别处理
  if (status.leadOff) {
    showLeadOffAlert();
  }
}
```

### 位运算解释

```js
flags = 0b00000101  // 二进制: bit0=1(ready), bit2=1(is_rest)

flags & 0x01  →  1  (true)   // 取 bit 0
flags & 0x02  →  0  (false)  // 取 bit 1
flags & 0x04  →  4  (true)   // 取 bit 2
```

---

## 8. 解析 FUSION 融合决策事件 (type 0x04)

**重要**：此包也是事件驱动，仅在决策结果变化时收到。包含 **三层警报信息**。

### 三层警报说明

```
AI 原始概率 ──→ ai_alert_level ──┐
         ──→ ai_result_code ──┐  │
                               │  │
HRV 突变幅度 ──→ hrv_alert_level ─┤
          ──→ hrv_result_code ─┤  │
                               ↓  ↓
                          final_alert_level (融合)
                               ↓
                           rec_code (行动建议)
```

| 字段 | 含义 | 来源 |
|------|------|------|
| `final_alert_level` | 融合后最终警报级别 | fuseDecisions() |
| `ai_alert_level` | AI 独立判定的警报级别 | analyzeAIPrediction() |
| `ai_result_code` | AI 触发的原因码 | AIResultCode 枚举 |
| `hrv_alert_level` | HRV 独立判定的警报级别 | analyzeHRVAlert() |
| `hrv_result_code` | HRV 触发的原因码 | HRVResultCode 枚举 |
| `rec_code` | 综合行动建议码 | RecCode 枚举 |

> 即使 `final_alert_level` 相同（如都是红色），`ai_alert` 和 `hrv_alert` 也能告诉用户
> 究竟是 AI 发现了问题还是 HRV 变了，帮助理解告警的原因。

### 包结构

```
Offset Size Type   Field
0      1    u8     type = 0x04
1      1    u8     seq
2      2    u16le  timestamp
4      1    u8     final_alert_level   融合最终警报级别 (0/1/2)
5      1    u8     state               0=REST, 1=EXERCISE
6      1    u8     ai_alert_level      AI判定的警报级别 (0/1/2)
7      1    u8     ai_result_code      AI 结果码
8      1    u8     hrv_alert_level     HRV判定的警报级别 (0/1/2)
9      1    u8     hrv_result_code     HRV 结果码
10     1    u8     rec_code            综合建议码
```

### 解析代码

```js
function handleFusionEvent(buf) {
  const header = parseHeader(buf);
  checkLostPackets(0x04, header.seq);

  const fusion = {
    finalAlertLevel: buf.getUint8(4),
    state:           buf.getUint8(5) === 0 ? 'REST' : 'EXERCISE',
    aiAlertLevel:    buf.getUint8(6),
    aiCode:          buf.getUint8(7),
    hrvAlertLevel:   buf.getUint8(8),
    hrvCode:         buf.getUint8(9),
    recCode:         buf.getUint8(10),
    timestamp:       resolveTimestamp(header.timestamp),
  };

  // 保存为当前状态
  currentFusion = fusion;

  // 将数字码映射为中文文本
  const aiText   = AI_RESULT_TEXT[fusion.aiCode]   || '未知';
  const hrvText  = HRV_RESULT_TEXT[fusion.hrvCode]  || '未知';
  const recText  = RECOMMENDATION_TEXT[fusion.recCode] || '未知';

  updateFusionDisplay(fusion, aiText, hrvText, recText);
}
```

---

## 9. 枚举码映射表

将以下映射表放在小程序的常量文件中。

```js
// ==================== AI 分析结果码 ====================
const AI_RESULT_TEXT = {
  0: '心电图正常',
  1: '高风险：心肌梗死/心肌肥厚概率偏高',
  2: '警告：ST-T改变或传导障碍',
  3: '注意：不确定模式，建议持续关注',
  4: 'AI 模型未就绪',
};

// ==================== HRV 分析结果码 ====================
const HRV_RESULT_TEXT = {
  0: 'HRV 模式正常',
  1: '中度 SDNN 下降',
  2: '严重 SDNN 下降',
  3: 'SDNN 过低（绝对值异常）',
  4: '基线采集中，请稍候...',
};

// ==================== 建议码 ====================
const RECOMMENDATION_TEXT = {
  0: '所有指标正常',
  1: '建议休息',
  2: '建议降低运动强度',
  3: '请立即停止运动',
  4: '请立即停止并检查身体状况',
  5: '检测到高风险，建议就医',
  6: '请持续监测',
  7: '请检查电极连接',
};

// ==================== 警报级别 ====================
const ALERT_LEVEL_TEXT = {
  0: '正常',
  1: '黄色预警',
  2: '红色警报',
};
const ALERT_LEVEL_COLOR = {
  0: '#4CAF50',  // 绿色
  1: '#FF9800',  // 橙色
  2: '#F44336',  // 红色
};
```

---

## 10. 波形绘制指南

### Canvas 2D 方案

```js
// 初始化 Canvas
const ctx = wx.createCanvasContext('ecgCanvas');
const WIDTH = 350;   // Canvas 宽度 (px)
const HEIGHT = 200;  // Canvas 高度 (px)

function drawWaveform() {
  const points = waveData;  // 全局波形缓冲区
  if (points.length < 2) return;

  // 背景
  ctx.setFillStyle('#0a0a0a');
  ctx.fillRect(0, 0, WIDTH, HEIGHT);

  // 波形线
  ctx.beginPath();
  ctx.setStrokeStyle('#00ff88');
  ctx.setLineWidth(1.5);

  const stepX = WIDTH / (points.length - 1);
  // ADC 范围 ±2048 左右（12位ADC），映射到 Canvas 高度
  const midY = HEIGHT / 2;
  const scaleY = HEIGHT / 4096;  // 覆盖 ±2048

  for (let i = 0; i < points.length; i++) {
    const x = i * stepX;
    const y = midY - (points[i] || 0) * scaleY;  // 翻转 y 轴
    if (i === 0 || isNaN(points[i])) {
      ctx.moveTo(x, y);
    } else {
      ctx.lineTo(x, y);
    }
  }

  ctx.stroke();
  ctx.draw();
}

// 每收到 WAVE 包后触发重绘
// 建议用 requestAnimationFrame 节流到 60fps
let drawPending = false;
function scheduleRedraw() {
  if (!drawPending) {
    drawPending = true;
    // 小程序中可以用定时器模拟
    setTimeout(() => {
      drawWaveform();
      drawPending = false;
    }, 16);  // ~60fps
  }
}
```

### 关键点

- **ADC 值范围**：AD8232 输出通过 ESP32 ADC 采样，典型值在 `±2048` 范围（12位 ADC），实际范围需根据硬件标定调整 `scaleY`
- **丢包处理**：NaN 点断开路径 `ctx.moveTo`，避免画出错误连线
- **性能**：3000 点的折线在小程序 Canvas 上渲染很快，无需虚拟化

---

## 11. 状态管理

由于 STATUS 和 FUSION 是事件驱动，小程序端需要维护全局状态：

```js
// 全局状态（初始值）
let currentStatus = {
  ready: false,
  leadOff: false,
  isRest: true,
  baselineSDNN: 0,
};

let currentFusion = {
  finalAlertLevel: 0,
  state: 'REST',
  aiAlertLevel: 0,
  aiCode: 4,      // NOT_AVAILABLE
  hrvAlertLevel: 0,
  hrvCode: 4,     // BASELINE_INIT
  recCode: 7,     // LEAD_OFF (初始状态)
};
```

> ESP32 端在每次 BLE 连接时重置内部跟踪变量，因此连接后会自动触发一次
> STATUS_EVENT 和 FUSION_EVENT，小程序无需主动读取特征值。

### 界面绑定

```js
// WXML 数据绑定
Page({
  data: {
    ready: false,
    leadOff: false,
    isRest: true,
    finalAlertLevel: 0,
    alertColor: '#4CAF50',
    alertText: '正常',

    // AI 详情
    aiAlertLevel: 0,
    aiAlertColor: '#4CAF50',
    aiResultText: 'AI 未就绪',

    // HRV 详情
    hrvAlertLevel: 0,
    hrvAlertColor: '#4CAF50',
    hrvResultText: '采集中...',
    mutation: '--',

    recText: '请连接电极',
    bpm: '--',
    sdnn: '--',
  },

  // 收到 STATUS 事件时更新
  onStatusUpdate(status) {
    this.setData({
      ready: status.ready,
      leadOff: status.leadOff,
      isRest: status.isRest,
      'hrv.baselineSDNN': status.baselineSDNN.toFixed(1),
    });
  },

  // 收到 FUSION 事件时更新（所有决策信息统一入口）
  onFusionUpdate(fusion) {
    this.setData({
      finalAlertLevel: fusion.finalAlertLevel,
      alertColor: ALERT_LEVEL_COLOR[fusion.finalAlertLevel],
      alertText: ALERT_LEVEL_TEXT[fusion.finalAlertLevel],

      aiAlertLevel: fusion.aiAlertLevel,
      aiAlertColor: ALERT_LEVEL_COLOR[fusion.aiAlertLevel],
      aiResultText: AI_RESULT_TEXT[fusion.aiCode],

      hrvAlertLevel: fusion.hrvAlertLevel,
      hrvAlertColor: ALERT_LEVEL_COLOR[fusion.hrvAlertLevel],
      hrvResultText: HRV_RESULT_TEXT[fusion.hrvCode],

      recText: RECOMMENDATION_TEXT[fusion.recCode],
    });
  },

  // 收到 HRV 指标时更新（纯数值，每秒刷新）
  onHRVUpdate(data) {
    this.setData({
      bpm: data.bpm.toFixed(1),
      sdnn: data.sdnn.toFixed(1),
      rmssd: data.rmssd.toFixed(1),
      pnn50: (data.pnn50 * 100).toFixed(0) + '%',
      healthRisk: (data.healthRisk * 100).toFixed(0) + '%',
      mutation: data.mutation.toFixed(1) + '%',
    });
  },
});
```

---

## 12. 完整代码参考

### 推荐文件结构

```
utils/
  ble-constants.js    // UUID、枚举码映射表
  ble-parser.js       // 四个 parse 函数
  wave-buffer.js      // 波形缓冲区管理
pages/
  monitor/
    monitor.js        // 页面逻辑
    monitor.wxml      // 界面模板
    monitor.wxss      // 样式
```

### ble-constants.js

```js
// BLE UUID
module.exports = {
  SERVICE_UUID:       '4fafc201-1fb5-459e-8fcc-c5c9c331914b',
  HRV_CHAR_UUID:      'beb5483e-36e1-4688-b7f5-ea07361b26a8',
  WAVEFORM_CHAR_UUID: 'a8b9c7d4-5e6f-7a8b-9c0d-e1f2a3b4c5d6',
  STATUS_CHAR_UUID:   'c6d7e8f9-a0b1-c2d3-e4f5-a6b7c8d9e0f1',

  AI_RESULT_TEXT: {
    0: '心电图正常',
    1: '高风险：心肌梗死/心肌肥厚概率偏高',
    2: '警告：ST-T改变或传导障碍',
    3: '注意：不确定模式，建议持续关注',
    4: 'AI 模型未就绪',
  },

  HRV_RESULT_TEXT: {
    0: 'HRV 模式正常',
    1: '中度 SDNN 下降',
    2: '严重 SDNN 下降',
    3: 'SDNN 过低',
    4: '基线采集中',
  },

  RECOMMENDATION_TEXT: {
    0: '所有指标正常',
    1: '建议休息',
    2: '建议降低运动强度',
    3: '请立即停止运动',
    4: '请立即停止并检查',
    5: '高风险，建议就医',
    6: '请持续监测',
    7: '请检查电极连接',
  },

  ALERT_COLOR: ['#4CAF50', '#FF9800', '#F44336'],
};
```

### ble-parser.js

```js
const C = require('./ble-constants');

function parseHeader(buf) {
  return {
    type:      buf.getUint8(0),
    seq:       buf.getUint8(1),
    timestamp: buf.getUint16(2, true),
  };
}

// 时间戳展开（处理65秒循环）
let timeBase = 0, lastRawTs = 0;
function resolveTs(rawTs) {
  if (rawTs < lastRawTs) timeBase += 65536;
  lastRawTs = rawTs;
  return timeBase + rawTs;
}

function parseWaveform(buf) {
  const h = parseHeader(buf);
  const count = buf.getUint8(4);
  const points = [];
  for (let i = 0; i < count; i++) {
    points.push(buf.getInt16(5 + i * 2, true));
  }
  return { ...h, points, timestamp: resolveTs(h.timestamp) };
}

function parseHRVMetrics(buf) {
  const h = parseHeader(buf);
  return {
    ...h,
    bpm:        buf.getUint16(4, true) / 10.0,
    ibi:        buf.getUint16(6, true),
    sdnn:       buf.getUint16(8, true) / 10.0,
    sdsd:       buf.getUint16(10, true) / 10.0,
    rmssd:      buf.getUint16(12, true) / 10.0,
    pnn20:      buf.getUint8(14) / 100.0,
    pnn50:      buf.getUint8(15) / 100.0,
    healthRisk: buf.getUint8(16) / 100.0,
    mutation:   buf.getUint8(17) / 2.0,
    timestamp:  resolveTs(h.timestamp),
  };
}

function parseStatusEvent(buf) {
  const h = parseHeader(buf);
  const flags = buf.getUint8(4);
  return {
    ...h,
    ready:      !!(flags & 0x01),
    leadOff:    !!(flags & 0x02),
    isRest:     !!(flags & 0x04),
    baselineSDNN: buf.getUint16(5, true) / 10.0,
    timestamp:  resolveTs(h.timestamp),
  };
}

function parseFusionEvent(buf) {
  const h = parseHeader(buf);
  return {
    ...h,
    finalAlertLevel: buf.getUint8(4),
    state:           buf.getUint8(5) === 0 ? 'REST' : 'EXERCISE',
    aiAlertLevel:    buf.getUint8(6),
    aiCode:          buf.getUint8(7),
    hrvAlertLevel:   buf.getUint8(8),
    hrvCode:         buf.getUint8(9),
    recCode:         buf.getUint8(10),
    timestamp:       resolveTs(h.timestamp),
  };
}

// 数据路由
function parsePacket(value) {
  const buf = new DataView(value);
  const type = buf.getUint8(0);
  switch (type) {
    case 0x01: return { category: 'wave',   data: parseWaveform(buf) };
    case 0x02: return { category: 'hrv',    data: parseHRVMetrics(buf) };
    case 0x03: return { category: 'status',  data: parseStatusEvent(buf) };
    case 0x04: return { category: 'fusion',  data: parseFusionEvent(buf) };
    default:   return null;
  }
}

module.exports = { parsePacket };
```

### 页面中使用

```js
const { parsePacket } = require('../../utils/ble-parser');
const C = require('../../utils/ble-constants');

Page({
  data: {
    wavePoints: [],  // 波形数据
    hrv: {},
    status: { ready: false, leadOff: false },
    fusion: {},
  },

  onLoad() {
    wx.onBLECharacteristicValueChange((res) => {
      const result = parsePacket(res.value);
      if (!result) return;

      switch (result.category) {
        case 'wave':
          this.onWaveData(result.data);
          break;
        case 'hrv':
          this.onHRVData(result.data);
          break;
        case 'status':
          this.onStatusData(result.data);
          break;
        case 'fusion':
          this.onFusionData(result.data);
          break;
      }
    });
  },

  onWaveData(pkt) {
    // 追加到波形数组
    const points = this.data.wavePoints.concat(pkt.points);
    if (points.length > 3000) points.splice(0, points.length - 3000);
    this.setData({ wavePoints: points });
    this.scheduleRedraw();
  },

  onHRVData(pkt) {
    this.setData({
      'hrv.bpm':        pkt.bpm.toFixed(1),
      'hrv.sdnn':       pkt.sdnn.toFixed(1),
      'hrv.rmssd':      pkt.rmssd.toFixed(1),
      'hrv.pnn50':      (pkt.pnn50 * 100).toFixed(0) + '%',
      'hrv.healthRisk': (pkt.healthRisk * 100).toFixed(0) + '%',
      'hrv.mutation':   pkt.mutation.toFixed(1) + '%',
    });
  },

  onStatusData(pkt) {
    this.setData({
      'status.ready': pkt.ready,
      'status.leadOff': pkt.leadOff,
      'status.isRest': pkt.isRest,
      'status.baselineSDNN': pkt.baselineSDNN.toFixed(1),
    });

    if (pkt.leadOff) {
      wx.showModal({ title: '导联脱落', content: '请检查电极连接', showCancel: false });
    }
  },

  onFusionData(pkt) {
    this.setData({
      'fusion.finalAlertLevel': pkt.finalAlertLevel,
      'fusion.alertColor': C.ALERT_COLOR[pkt.finalAlertLevel],
      'fusion.state': pkt.state,

      // AI 判定详情
      'fusion.aiAlertLevel': pkt.aiAlertLevel,
      'fusion.aiText': C.AI_RESULT_TEXT[pkt.aiCode],

      // HRV 判定详情
      'fusion.hrvAlertLevel': pkt.hrvAlertLevel,
      'fusion.hrvText': C.HRV_RESULT_TEXT[pkt.hrvCode],

      'fusion.recText': C.RECOMMENDATION_TEXT[pkt.recCode],
    });
  },
});
```

---

## 附录：常见问题

### Q: 为什么 DataView 的第二个参数是 `true`？

`true` 表示小端序（Little-Endian）。ESP32 是 little-endian 架构，发出来的多字节整数低字节在前。JavaScript 默认是大端序，所以必须显式指定 `true`。

### Q: 为什么 bpm 要除以 10？

原始值 `725` 代表 `72.5 BPM`。用整数存浮点数可以节省空间（2 字节 vs 字符串 "72.5" 占 4 字节），且避免浮点精度问题。

### Q: 为什么 HRV_METRICS 和 FUSION_EVENT 分开？

HRV_METRICS 每秒发一次，包含连续变化的生理数值（心率、SDNN等）。
FUSION_EVENT 只在决策变化时发，包含警报级别和原因码。
分开后避免了每秒重复发送不变的决策信息，同时保证了指标数据的实时性。

### Q: mutation（突变幅度）怎么用？

`mutation_x2 / 2.0` 得到百分比。0% 表示 SDNN 无下降（正常），40% 以上触发黄色预警，70% 以上触发红色预警。可以画一个仪表盘或进度条展示。

### Q: 如何展示 AI 和 HRV 各自的判断？

FUSION_EVENT 中包含 `ai_alert_level` 和 `hrv_alert_level`，分别表示 AI 和 HRV 独立判定的警报级别。可以在 UI 上分别展示两个子模块的判定结果，帮助用户理解最终融合结论的依据。

### Q: 收不到 STATUS/FUSION 事件怎么办？

ESP32 端在每次 BLE 连接时会重置内部跟踪状态，连接建立后会自动触发 STATUS_EVENT 和 FUSION_EVENT。如果仍然收不到：
1. 确认已订阅 Status 特征值的 notify
2. 检查 MTU 是否设置到 185
3. 尝试在连接成功后延迟 500ms 再开始监听

### Q: 波形看起来不连续怎么办？

1. 检查序列号是否有跳号（丢包）
2. 丢包处插入 NaN 断开路径
3. 确认 MTU 已设置到 185

### Q: 如何处理断线重连？

```js
wx.onBLEConnectionStateChange((res) => {
  if (!res.connected) {
    // 停止波形渲染
    // 尝试自动重连
    setTimeout(() => connectDevice(res.deviceId), 1000);
  }
});
```
