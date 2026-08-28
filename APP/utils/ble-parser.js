// ╔══════════════════════════════════════════════╗
// ║  BLE 数据解析器 — 四种二进制包解析           ║
// ╚══════════════════════════════════════════════╝
//
// 解析 ESP32_ECG_Monitor 发送的二进制 BLE 数据。
// 所有多字节整数采用 Little-Endian（小端序）。
// DataView.getUint16(offset, true) 中 true = 小端序。

// ==================== 时间戳展开（处理 65 秒循环回绕） ====================
let timeBase = 0;
let lastRawTs = 0;

function resolveTimestamp(rawTs) {
  if (rawTs < lastRawTs) {
    timeBase += 65536;  // 回绕检测
  }
  lastRawTs = rawTs;
  return timeBase + rawTs;
}

// ==================== 公共包头解析 ====================
// 返回 { type, seq, timestamp }
function parseHeader(buf) {
  return {
    type:      buf.getUint8(0),
    seq:       buf.getUint8(1),
    timestamp: buf.getUint16(2, true),
  };
}

// ==================== 丢包检测 ====================
const lastSeq = { 0x01: -1, 0x02: -1, 0x03: -1, 0x04: -1 };

function checkLostPackets(type, seq) {
  if (lastSeq[type] >= 0) {
    const expected = (lastSeq[type] + 1) & 0xFF;
    if (seq !== expected) {
      const lost = (seq - expected + 256) % 256;
      console.warn(`[BLE] 包类型 0x${type.toString(16)}: 丢包 ${lost} 个 (期望 ${expected}, 收到 ${seq})`);
    }
  }
  lastSeq[type] = seq;
}

// ==================== 解析 WAVE 波形包 (type 0x01) ====================
// 布局: [0]type [1]seq [2-3]ts [4]count [5-6]v0 [7-8]v1 ...
function parseWaveform(buf) {
  const h = parseHeader(buf);
  checkLostPackets(0x01, h.seq);

  const count = buf.getUint8(4);
  const points = [];
  for (let i = 0; i < count; i++) {
    points.push(buf.getInt16(5 + i * 2, true));
  }

  return {
    ...h,
    points,
    timestamp: resolveTimestamp(h.timestamp),
  };
}

// ==================== 解析 HRV 指标包 (type 0x02) ====================
// 布局: 4 字节头 + 14 字节 payload = 18 字节
// [4-5]bpm_x10 [6-7]ibi [8-9]sdnn_x10 [10-11]sdsd_x10
// [12-13]rmssd_x10 [14]pnn20 [15]pnn50 [16]risk [17]mutation
function parseHRVMetrics(buf) {
  const h = parseHeader(buf);
  checkLostPackets(0x02, h.seq);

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
    timestamp:  resolveTimestamp(h.timestamp),
  };
}

// ==================== 解析 STATUS 状态事件 (type 0x03) ====================
// 布局: 4 字节头 + 3 字节 payload = 7 字节
// [4]flags [5-6]baseline_sdnn_x10
// flags: bit0=ready, bit1=lead_off, bit2=is_rest
function parseStatusEvent(buf) {
  const h = parseHeader(buf);
  checkLostPackets(0x03, h.seq);

  const flags = buf.getUint8(4);

  return {
    ...h,
    ready:        !!(flags & 0x01),
    leadOff:      !!(flags & 0x02),
    isRest:       !!(flags & 0x04),
    baselineSDNN: buf.getUint16(5, true) / 10.0,
    timestamp:    resolveTimestamp(h.timestamp),
  };
}

// ==================== 解析 FUSION 融合决策 (type 0x04) ====================
// 布局: 4 字节头 + 7 字节 payload = 11 字节
// [4]alert_level [5]state [6]ai_alert [7]ai_code
// [8]hrv_alert [9]hrv_code [10]rec_code
function parseFusionEvent(buf) {
  const h = parseHeader(buf);
  checkLostPackets(0x04, h.seq);

  return {
    ...h,
    finalAlertLevel: buf.getUint8(4),
    state:           buf.getUint8(5) === 0 ? 'REST' : 'EXERCISE',
    aiAlertLevel:    buf.getUint8(6),
    aiCode:          buf.getUint8(7),
    hrvAlertLevel:   buf.getUint8(8),
    hrvCode:         buf.getUint8(9),
    recCode:         buf.getUint8(10),
    timestamp:       resolveTimestamp(h.timestamp),
  };
}

// ==================== 数据路由 ====================
// 入口函数 — 根据第一个字节路由到对应解析器
// 返回 { category, data } 或 null
function parsePacket(value) {
  const buf = new DataView(value);
  if (buf.byteLength < 4) return null;  // 包太小，无效

  const type = buf.getUint8(0);

  switch (type) {
    case 0x01: return { category: 'wave',   data: parseWaveform(buf) };
    case 0x02: return { category: 'hrv',    data: parseHRVMetrics(buf) };
    case 0x03: return { category: 'status', data: parseStatusEvent(buf) };
    case 0x04: return { category: 'fusion', data: parseFusionEvent(buf) };
    default:
      console.warn('[BLE] 未知包类型:', type);
      return null;
  }
}

module.exports = { parsePacket };
