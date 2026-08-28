// ╔══════════════════════════════════════════════╗
// ║  仪表盘页逻辑                                ║
// ╚══════════════════════════════════════════════╝

const C = require('../../utils/ble-constants');

Page({
  data: {
    // BLE 状态
    bleState: 'disconnected',       // disconnected | searching | connecting | connected | reconnecting
    bleStateClass: 'disconnected',
    deviceDisplayName: '未连接设备',
    bleStatusText: '点击搜索设备开始监测',
    rssi: 0,
    foundDevices: [],

    // 系统状态
    currentStatus: {
      ready: false,
      leadOff: false,
      isRest: true,
      baselineSDNN: 0,
    },

    // 当前融合
    currentFusion: {
      finalAlertLevel: 0,
      state: 'REST',
      aiAlertLevel: 0,
      aiCode: 4,
      hrvAlertLevel: 0,
      hrvCode: 4,
      recCode: 7,
    },

    // HRV 指标
    hrvMetrics: {
      bpm: 0,
      ibi: 0,
      sdnn: 0,
      sdsd: 0,
      rmssd: 0,
      pnn20: 0,
      pnn50: 0,
      healthRisk: 0,
      mutation: 0,
    },

    // 预警
    alertTitle: '✅ 正常',
    alertDesc: '所有指标正常',
    alertBgClass: 'normal',
    alertColorClass: 'normal',

    // 心率
    bpmDisplay: '--',
    bpmColorClass: '',
    bpmAnimClass: '',

    // AI风险
    riskDisplay: '--',
    riskColorClass: '',
    aiShortResult: '等待数据',

    // 突变
    mutationColorClass: '',
    mutationStatus: '等待数据',

    // 格式化后的指标显示 (WXML .toFixed() 替代)
    sdnnDisplay: '0.0',
    rmssdDisplay: '0.0',
    pnn50Display: '0',
    mutationDisplay: '0.0',
    baselineSDNNDisplay: '0.0',

    // 波形
    waveExpanded: false,
    wavePoints: [],
  },

  // ═══════════ 定时器 ═══════════
  refreshTimer: null,
  waveDrawTimer: null,
  searchTimeout: null,

  // ═══════════ 生命周期 ═══════════
  onLoad() {
    // 从 globalData 初始化
    this.syncFromGlobal();
  },

  onShow() {
    this.syncFromGlobal();
    // 每秒刷新界面
    this.refreshTimer = setInterval(() => {
      this.syncFromGlobal();
    }, 1000);

    // 波形重绘 (10fps)
    this.waveDrawTimer = setInterval(() => {
      if (this.data.wavePoints.length > 0) {
        this.drawWaveform();
      }
    }, 100);
  },

  onHide() {
    if (this.refreshTimer) {
      clearInterval(this.refreshTimer);
      this.refreshTimer = null;
    }
    if (this.waveDrawTimer) {
      clearInterval(this.waveDrawTimer);
      this.waveDrawTimer = null;
    }
  },

  onUnload() {
    this.onHide();
  },

  // ═══════════ 数据同步 ═══════════
  syncFromGlobal() {
    const app = getApp();
    const gd = app.globalData;

    // BLE 状态（优先级：connected > connecting > searching > disconnected）
    let bleState = 'disconnected';
    if (gd.connected) {
      bleState = 'connected';
    } else if (gd.connecting) {
      bleState = 'connecting';
    } else if (gd.searching) {
      bleState = 'searching';
    }

    // 设备名 + 状态文案
    let deviceDisplayName = '未连接设备';
    let bleStatusText = '点击搜索设备开始监测';

    if (gd.connected) {
      deviceDisplayName = gd.deviceName || 'ESP32_ECG_Monitor';
      bleStatusText = '● 已连接  |  信号: ' + gd.rssi + ' dBm';
    } else if (gd.connecting) {
      deviceDisplayName = 'ESP32_ECG_Monitor';
      bleStatusText = '⏳ 正在连接设备...';
    } else if (gd.searching) {
      deviceDisplayName = '正在搜索...';
      bleStatusText = '🔍 搜索附近的 ESP32 设备';
    }

    // 预警计算
    const fusion = gd.currentFusion || this.data.currentFusion;
    const alertTitle = C.ALERT_LEVEL_LABEL[fusion.finalAlertLevel] || '✅ 正常';
    const alertDesc = C.RECOMMENDATION_TEXT[fusion.recCode] || '等待数据...';
    const alertBgClass = ['normal', 'warning', 'danger'][fusion.finalAlertLevel] || 'normal';
    const alertColorClass = ['normal', 'warning', 'danger'][fusion.finalAlertLevel] || 'normal';

    // 心率 — 合理性过滤 + 滑动平均平滑
    const hrv = gd.hrvMetrics || this.data.hrvMetrics;
    let rawBpm = hrv.bpm;
    // 钳位到合理范围 (30-220 BPM)，超出视为噪声
    if (rawBpm > 220 || rawBpm < 30) rawBpm = 0;

    // 3 点滑动平均平滑 (存储历史值)
    if (!this._bpmHistory) this._bpmHistory = [];
    if (rawBpm > 0) {
      this._bpmHistory.push(rawBpm);
      if (this._bpmHistory.length > 3) this._bpmHistory.shift();
    }
    const smoothedBpm = rawBpm > 0
      ? this._bpmHistory.reduce((a, b) => a + b, 0) / this._bpmHistory.length
      : 0;

    const bpmDisplay = smoothedBpm > 0 ? smoothedBpm.toFixed(1) : '--';
    let bpmColorClass = '';
    if (smoothedBpm > 0 && smoothedBpm < 50) {
      bpmColorClass = 'alert-warning';
    } else if (smoothedBpm > 120) {
      bpmColorClass = 'alert-warning';
    }

    // 心跳动画: 有心率数据时跳动
    const bpmAnimClass = smoothedBpm > 0 ? 'beating' : '';

    // AI 风险
    const riskDisplay = (hrv.healthRisk * 100).toFixed(0);
    let riskColorClass = '';
    if (hrv.healthRisk > 0.3) {
      riskColorClass = 'alert-danger';
    } else if (hrv.healthRisk > 0.15) {
      riskColorClass = 'alert-warning';
    }
    const aiShortResult = C.AI_RESULT_TEXT[fusion.aiCode]
      ? C.AI_RESULT_TEXT[fusion.aiCode].substring(0, 8)
      : '等待数据';

    // 突变
    let mutationColorClass = '';
    if (hrv.mutation > C.MUTATION_THRESHOLD_RED) {
      mutationColorClass = 'alert-danger';
    } else if (hrv.mutation > C.MUTATION_THRESHOLD_YELLOW) {
      mutationColorClass = 'alert-warning';
    }

    let mutationStatus = '正常';
    if (hrv.mutation > C.MUTATION_THRESHOLD_RED) {
      mutationStatus = '⚠️ 严重下降';
    } else if (hrv.mutation > C.MUTATION_THRESHOLD_YELLOW) {
      mutationStatus = '⚠️ 中度下降';
    }

    // 格式化指标 (WXML 不支持 .toFixed() 等 JS 方法)
    const sdnnDisplay = hrv.sdnn ? hrv.sdnn.toFixed(1) : '0.0';
    const rmssdDisplay = hrv.rmssd ? hrv.rmssd.toFixed(1) : '0.0';
    const pnn50Display = ((hrv.pnn50 || 0) * 100).toFixed(0);
    const mutationDisplay = hrv.mutation ? hrv.mutation.toFixed(1) : '0.0';
    const baselineSDNNDisplay = (gd.currentStatus && gd.currentStatus.baselineSDNN)
      ? gd.currentStatus.baselineSDNN.toFixed(1) : '0.0';

    this.setData({
      bleState,
      bleStateClass: bleState,
      deviceDisplayName,
      bleStatusText,
      rssi: gd.rssi || 0,

      currentStatus: gd.currentStatus || this.data.currentStatus,
      currentFusion: fusion,
      hrvMetrics: hrv,

      alertTitle,
      alertDesc,
      alertBgClass,
      alertColorClass,

      bpmDisplay,
      bpmColorClass,
      bpmAnimClass,

      riskDisplay,
      riskColorClass,
      aiShortResult,

      // 数据质量标记：RMSSD 数倍于正常值 → 信号噪声
      dataQualityWarn: (hrv.rmssd > 100 && hrv.bpm > 100),

      mutationColorClass,
      mutationStatus,

      sdnnDisplay,
      rmssdDisplay,
      pnn50Display,
      mutationDisplay,
      baselineSDNNDisplay,

      wavePoints: gd.wavePoints || [],
    });
  },

  // ═══════════ BLE 操作 ═══════════
  onSearchTap() {
    console.log('[DASH] ========== 用户点击「搜索设备」==========');
    const app = getApp();
    this.setData({ bleState: 'searching', foundDevices: [] });

    // 30 秒搜索超时，自动停止
    clearTimeout(this.searchTimeout);
    this.searchTimeout = setTimeout(() => {
      console.log('[DASH] 搜索超时(30s)，自动停止');
      if (this.data.bleState === 'searching') {
        app.stopSearch();
        this.setData({ bleState: 'disconnected', foundDevices: [] });
      }
    }, 30000);

    app.searchDevices((devices) => {
      console.log('[DASH] 设备列表更新:', devices.length, '个设备');
      devices.forEach((d, i) => {
        console.log('[DASH]   [' + i + ']', d.name || d.localName, '| fromSystem:', !!d._fromSystem, '| autoFailed:', !!d._autoFailed, '| RSSI:', d.RSSI);
      });
      this.setData({ foundDevices: devices });
    });
  },

  onCancelSearch() {
    console.log('[DASH] 用户取消搜索');
    const app = getApp();
    clearTimeout(this.searchTimeout);
    app.stopSearch();
    this.setData({ bleState: 'disconnected', foundDevices: [] });
  },

  onDeviceTap(e) {
    const device = e.currentTarget.dataset.device;
    if (!device) return;

    console.log('[DASH] ========== 用户点击设备 ==========');
    console.log('[DASH] deviceId:', device.deviceId);
    console.log('[DASH] name:', device.name || device.localName);
    console.log('[DASH] fromSystem:', !!device._fromSystem, 'autoFailed:', !!device._autoFailed);
    console.log('[DASH] RSSI:', device.RSSI);

    const app = getApp();
    this.setData({ bleState: 'connecting', foundDevices: [] });
    app.stopSearch();

    const name = device.name || device.localName || 'ESP32_ECG_Monitor';
    app.connectDevice(device.deviceId, name, device.RSSI);
  },

  onCancelConnect() {
    console.log('[DASH] 用户取消连接');
    const app = getApp();
    app.disconnectDevice();
    this.setData({ bleState: 'disconnected' });
  },

  onDisconnectTap() {
    console.log('[DASH] 用户点击断开');
    const app = getApp();
    app.disconnectDevice();
    this.setData({ bleState: 'disconnected' });
  },

  // ═══════════ 波形折叠 ═══════════
  onToggleWave() {
    this.setData({ waveExpanded: !this.data.waveExpanded });
    // 切换后立即重绘
    setTimeout(() => this.drawWaveform(), 100);
  },

  // ═══════════ Canvas 波形绘制 ═══════════
  drawWaveform() {
    const points = this.data.wavePoints;
    if (points.length < 2) return;

    const canvasId = this.data.waveExpanded ? 'waveFullCanvas' : 'waveMiniCanvas';

    const query = wx.createSelectorQuery().in(this);
    query.select('#' + canvasId)
      .fields({ node: false, size: true })
      .exec((res) => {
        if (!res || !res[0]) return;

        const W = res[0].width;
        const H = res[0].height;
        if (W < 2 || H < 2) return;

        const ctx = wx.createCanvasContext(canvasId, this);

        // 深色背景
        ctx.setFillStyle('#0a0a1a');
        ctx.fillRect(0, 0, W, H);

        // 水平网格线
        ctx.setStrokeStyle('rgba(255,255,255,0.06)');
        ctx.setLineWidth(0.5);
        for (let i = 1; i <= 3; i++) {
          const y = (H / 4) * i;
          ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(W, y); ctx.stroke();
        }

        // 垂直网格线（每秒一条，100Hz = 每100点一条）
        const ptsPerSec = 100;
        ctx.setStrokeStyle('rgba(255,255,255,0.03)');
        for (let s = 1; s < 10; s++) {
          const x = (s * ptsPerSec / points.length) * W;
          ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, H); ctx.stroke();
        }

        // ═══════════════════════════════════════════
        // 医用 ECG 渲染：按像素降采样 + 画 min-max 包络
        // 每个像素列取该列数据的 min/max，画竖线连接，
        // 这样不管原始数据多少点，显示始终清晰不拥挤
        // ═══════════════════════════════════════════
        const N = points.length;
        const ptsPerCol = N / W;  // 每像素列对应的原始数据点数

        // 先扫一遍找全局 min/max（用于 Y 轴映射）
        let gMin = Infinity, gMax = -Infinity;
        for (let i = 0; i < N; i++) {
          const v = points[i];
          if (!isNaN(v)) {
            if (v < gMin) gMin = v;
            if (v > gMax) gMax = v;
          }
        }
        if (gMin === Infinity) return;
        const margin = (gMax - gMin) * 0.1 || 100;
        gMin -= margin;
        gMax += margin;
        const gRange = gMax - gMin;

        const toY = (v) => H - ((v - gMin) / gRange) * H;

        ctx.setStrokeStyle('#00e676');
        ctx.setLineWidth(1);

        // ═══════════════════════════════════════════
        // 降采样：每像素列取中位值，连成单根波形线
        // 清晰不拥挤，类心电图机显示效果
        // ═══════════════════════════════════════════
        const sampled = [];  // [{x, y}]
        if (ptsPerCol <= 1.5) {
          // 数据点 ≤ 像素 → 直接用原始点
          const stepX = W / (N - 1);
          for (let i = 0; i < N; i++) {
            const v = points[i];
            if (!isNaN(v)) {
              sampled.push({ x: i * stepX, y: toY(v) });
            }
          }
        } else {
          // 数据点 > 像素 → 每列取中值
          for (let col = 0; col < W; col++) {
            const start = Math.floor(col * ptsPerCol);
            const end = Math.floor((col + 1) * ptsPerCol);
            const colVals = [];
            for (let j = start; j < end && j < N; j++) {
              const v = points[j];
              if (!isNaN(v)) colVals.push(v);
            }
            if (colVals.length === 0) continue;
            colVals.sort((a, b) => a - b);
            const mid = colVals[Math.floor(colVals.length / 2)];
            sampled.push({ x: col + 0.5, y: toY(mid) });
          }
        }

        if (sampled.length < 2) return;

        // 画波形线
        ctx.beginPath();
        ctx.setStrokeStyle('#00e676');
        ctx.setLineWidth(1.2);
        ctx.setLineCap('round');
        ctx.setLineJoin('round');
        ctx.moveTo(sampled[0].x, sampled[0].y);
        for (let i = 1; i < sampled.length; i++) {
          ctx.lineTo(sampled[i].x, sampled[i].y);
        }
        ctx.stroke();

        ctx.draw();
      });
  },

  // ═══════════ 页面导航 ═══════════
  onGoDetail() {
    wx.navigateTo({ url: '/pages/detail/detail' });
  },

  onGoHistory() {
    wx.navigateTo({ url: '/pages/history/history' });
  },
});
