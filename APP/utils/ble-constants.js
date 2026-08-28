// ╔══════════════════════════════════════════════╗
// ║  BLE 常量 — UUID + 枚举码映射表              ║
// ╚══════════════════════════════════════════════╝

module.exports = {
  // BLE UUID
  SERVICE_UUID:       '4fafc201-1fb5-459e-8fcc-c5c9c331914b',
  HRV_CHAR_UUID:      'beb5483e-36e1-4688-b7f5-ea07361b26a8',
  WAVEFORM_CHAR_UUID: 'a8b9c7d4-5e6f-7a8b-9c0d-e1f2a3b4c5d6',
  STATUS_CHAR_UUID:   'c6d7e8f9-a0b1-c2d3-e4f5-a6b7c8d9e0f1',

  // 设备名
  DEVICE_NAME: 'ESP32_ECG_Monitor',

  // ==================== AI 分析结果码 ====================
  AI_RESULT_TEXT: {
    0: '心电图正常',
    1: '高风险：心肌梗死/心肌肥厚概率偏高',
    2: '警告：ST-T改变或传导障碍',
    3: '注意：不确定模式，建议持续关注',
    4: 'AI 模型未就绪',
  },

  // ==================== HRV 分析结果码 ====================
  HRV_RESULT_TEXT: {
    0: 'HRV 模式正常',
    1: '中度 SDNN 下降',
    2: '严重 SDNN 下降',
    3: 'SDNN 过低（绝对值异常）',
    4: '基线采集中，请稍候...',
  },

  // ==================== 综合建议码 ====================
  RECOMMENDATION_TEXT: {
    0: '所有指标正常',
    1: '建议休息',
    2: '建议降低运动强度',
    3: '请立即停止运动',
    4: '请立即停止并检查身体状况',
    5: '检测到高风险，建议就医',
    6: '请持续监测',
    7: '请检查电极连接',
  },

  // ==================== 警报级别 ====================
  ALERT_LEVEL_TEXT: {
    0: '正常',
    1: '黄色预警',
    2: '红色警报',
  },

  // 警报级别对应中文标签
  ALERT_LEVEL_LABEL: {
    0: '✅ 正常',
    1: '🟡 黄色预警',
    2: '🔴 红色警报',
  },

  // ==================== 颜色映射 ====================
  ALERT_COLOR: ['#4CAF50', '#FF9800', '#F44336'],

  // AI 五分类颜色
  AI_CLASS_COLORS: {
    0: '#4CAF50',  // NORM 绿
    1: '#F44336',  // MI   红
    2: '#FF9800',  // STTC 橙
    3: '#FF9800',  // CD   橙
    4: '#F44336',  // HYP  红
  },

  AI_CLASS_NAMES: ['NORM', 'MI', 'STTC', 'CD', 'HYP'],
  AI_CLASS_NAMES_CN: ['正常', '心肌梗死', 'ST-T改变', '传导障碍', '心肌肥厚'],

  // ==================== 指标阈值 ====================
  MUTATION_THRESHOLD_YELLOW: 40,  // HRV 突变黄色阈值
  MUTATION_THRESHOLD_RED: 70,     // HRV 突变红色阈值

  // ==================== 心率阈值 ====================
  BPM_REST_THRESHOLD: 90,   // ≤90 = 静息
  BPM_LOW_THRESHOLD: 50,    // <50 = 心动过缓
  BPM_HIGH_THRESHOLD: 120,  // >120 = 心动过速

  // ==================== BLE 连接状态 ====================
  BLE_STATE: {
    DISCONNECTED: 'disconnected',
    SEARCHING: 'searching',
    CONNECTING: 'connecting',
    CONNECTED: 'connected',
    RECONNECTING: 'reconnecting',
  },
};
