// ╔══════════════════════════════════════════════╗
// ║  数据日志模块 — 会话记录 + 本地持久化          ║
// ╚══════════════════════════════════════════════╝
//
// 功能：
// 1. 会话内实时记录 HRV / Status / Fusion 数据
// 2. 每 10 条写入 wx.Storage 持久化（数据不丢失）
// 3. 导出 JSON 供数据分析

const STORAGE_KEY = 'hrv_session_data';
const MAX_SESSION_RECORDS = 5000;   // 内存最多保留 5000 条
const PERSIST_INTERVAL = 10;        // 每 10 条持久化一次

// 会话数据容器
let session = {
  startTime: 0,
  records: [],        // { ts, type, data }
  stats: { hrv: 0, status: 0, fusion: 0 },
};

// 从 Storage 恢复历史数据
function loadHistory() {
  try {
    const raw = wx.getStorageSync(STORAGE_KEY);
    return raw ? JSON.parse(raw) : [];
  } catch (e) {
    console.warn('[LOG] 加载历史数据失败:', e);
    return [];
  }
}

// 持久化当前会话到 Storage（追加模式）
let _pendingCount = 0;
function persistToStorage() {
  try {
    const history = loadHistory();
    // 将本次会话的记录追加到历史
    history.push({
      startTime: session.startTime,
      endTime: Date.now(),
      recordCount: session.records.length,
      stats: { ...session.stats },
      // 只存摘要，不存全量波形点（太大）
      summary: buildSummary(),
      sampleRecords: session.records.filter((_, i) => i % 10 === 0), // 每 10 条取 1 条采样
    });
    // 只保留最近 50 个会话
    while (history.length > 50) history.shift();
    wx.setStorageSync(STORAGE_KEY, JSON.stringify(history));
    _pendingCount = 0;
  } catch (e) {
    console.warn('[LOG] 持久化失败:', e);
  }
}

// 构建当前会话摘要
function buildSummary() {
  const hrvRecords = session.records.filter(r => r.type === 'hrv');
  if (hrvRecords.length === 0) return null;

  const bpmValues = hrvRecords.map(r => r.data.bpm).filter(v => v > 0);
  const sdnnValues = hrvRecords.map(r => r.data.sdnn).filter(v => v > 0);

  return {
    bpm: {
      min: bpmValues.length ? Math.min(...bpmValues).toFixed(1) : '--',
      max: bpmValues.length ? Math.max(...bpmValues).toFixed(1) : '--',
      avg: bpmValues.length ? (bpmValues.reduce((a, b) => a + b, 0) / bpmValues.length).toFixed(1) : '--',
    },
    sdnn: {
      min: sdnnValues.length ? Math.min(...sdnnValues).toFixed(1) : '--',
      max: sdnnValues.length ? Math.max(...sdnnValues).toFixed(1) : '--',
      avg: sdnnValues.length ? (sdnnValues.reduce((a, b) => a + b, 0) / sdnnValues.length).toFixed(1) : '--',
    },
  };
}

// ═══════════════════════════════════════════
//  公开 API
// ═══════════════════════════════════════════

/** 开始新会话 */
function startSession() {
  // 先持久化旧会话
  if (session.records.length > 0) {
    persistToStorage();
  }
  session = {
    startTime: Date.now(),
    records: [],
    stats: { hrv: 0, status: 0, fusion: 0 },
  };
  _pendingCount = 0;
  console.log('[LOG] ====== 新数据会话开始 ======');
  console.log('[LOG] 时间:', new Date(session.startTime).toLocaleString());
}

/** 记录一条数据 */
function record(type, data) {
  if (!session.startTime) startSession();

  const record = {
    ts: Date.now(),
    type,
    data: { ...data }, // 浅拷贝
  };

  session.records.push(record);
  session.stats[type] = (session.stats[type] || 0) + 1;

  // 限制内存用量
  if (session.records.length > MAX_SESSION_RECORDS) {
    session.records = session.records.slice(-MAX_SESSION_RECORDS);
  }

  // 定期持久化
  _pendingCount++;
  if (_pendingCount >= PERSIST_INTERVAL) {
    persistToStorage();
  }
}

/** 获取当前会话数据 */
function getSessionData() {
  return {
    startTime: session.startTime,
    recordCount: session.records.length,
    stats: { ...session.stats },
    records: session.records,
    summary: buildSummary(),
  };
}

/** 获取历史会话列表 */
function getHistorySessions() {
  return loadHistory();
}

/** 导出当前会话为 JSON 字符串 */
function exportSessionJSON() {
  return JSON.stringify(getSessionData(), null, 2);
}

/** 导出全部历史数据 */
function exportAllJSON() {
  const history = loadHistory();
  const current = getSessionData();
  return JSON.stringify({
    exportedAt: new Date().toISOString(),
    currentSession: current,
    historySessions: history,
  }, null, 2);
}

/** 清空所有数据 */
function clearAll() {
  session = { startTime: 0, records: [], stats: { hrv: 0, status: 0, fusion: 0 } };
  _pendingCount = 0;
  try { wx.removeStorageSync(STORAGE_KEY); } catch (e) {}
  console.log('[LOG] 所有数据已清空');
}

/** 结束当前会话（持久化并重置） */
function endSession() {
  if (session.records.length > 0) {
    persistToStorage();
    console.log('[LOG] ====== 会话结束 ======');
    console.log('[LOG] 记录数:', session.records.length, '| 摘要:', JSON.stringify(buildSummary()));
  }
  session = { startTime: 0, records: [], stats: { hrv: 0, status: 0, fusion: 0 } };
  _pendingCount = 0;
}

module.exports = {
  startSession,
  record,
  endSession,
  getSessionData,
  getHistorySessions,
  exportSessionJSON,
  exportAllJSON,
  clearAll,
};
