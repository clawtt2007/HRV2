// ╔══════════════════════════════════════════════╗
// ║  诊断详情页逻辑                              ║
// ╚══════════════════════════════════════════════╝

const C = require('../../utils/ble-constants');

Page({
  data: {
    // 融合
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

    // 系统状态
    currentStatus: {
      ready: false,
      leadOff: false,
      isRest: true,
      baselineSDNN: 0,
    },

    // 预警
    alertTitle: '✅ 正常',
    alertDesc: '所有指标正常',
    alertBgClass: 'normal',
    alertColorClass: 'normal',

    // AI 判定
    aiVerdict: '等待数据...',
    aiVerdictClass: '',

    // HRV 判定
    hrvVerdict: '等待数据...',
    hrvVerdictClass: '',
    mutationColorClass: '',
    mutationLevel: 'normal',
    hrvBarWidth: 100,

    // 趋势
    trendHighBpm: '--',
    trendLowBpm: '--',
  },

  refreshTimer: null,

  onLoad() {
    this.syncData();
  },

  onShow() {
    this.syncData();
    this.refreshTimer = setInterval(() => {
      this.syncData();
    }, 1000);
  },

  onHide() {
    if (this.refreshTimer) {
      clearInterval(this.refreshTimer);
      this.refreshTimer = null;
    }
  },

  onReady() {
    // 等 Canvas 准备好后绘制一次
    setTimeout(() => this.drawAIBars(), 300);
  },

  syncData() {
    const app = getApp();
    const gd = app.globalData;

    const fusion = gd.currentFusion || this.data.currentFusion;
    const hrv = gd.hrvMetrics || this.data.hrvMetrics;
    const status = gd.currentStatus || this.data.currentStatus;

    // 预警
    const alertTitle = C.ALERT_LEVEL_LABEL[fusion.finalAlertLevel] || '✅ 正常';
    const alertDesc = C.RECOMMENDATION_TEXT[fusion.recCode] || '等待数据...';
    const alertBgClass = ['normal', 'warning', 'danger'][fusion.finalAlertLevel] || 'normal';
    const alertColorClass = ['normal', 'warning', 'danger'][fusion.finalAlertLevel] || 'normal';

    // AI 判定
    const aiVerdict = C.AI_RESULT_TEXT[fusion.aiCode] || '等待数据...';
    let aiVerdictClass = '';
    if (fusion.aiAlertLevel === 2) aiVerdictClass = 'alert-danger';
    else if (fusion.aiAlertLevel === 1) aiVerdictClass = 'alert-warning';
    else aiVerdictClass = 'alert-normal';

    // HRV 判定
    const hrvVerdict = C.HRV_RESULT_TEXT[fusion.hrvCode] || '等待数据...';
    let hrvVerdictClass = '';
    if (fusion.hrvAlertLevel === 2) hrvVerdictClass = 'alert-danger';
    else if (fusion.hrvAlertLevel === 1) hrvVerdictClass = 'alert-warning';
    else hrvVerdictClass = 'alert-normal';

    // 突变颜色
    let mutationColorClass = '';
    let mutationLevel = 'normal';
    if (hrv.mutation > C.MUTATION_THRESHOLD_RED) {
      mutationColorClass = 'alert-danger';
      mutationLevel = 'danger';
    } else if (hrv.mutation > C.MUTATION_THRESHOLD_YELLOW) {
      mutationColorClass = 'alert-warning';
      mutationLevel = 'warning';
    }

    // HRV 对比进度条：当前值占基线的百分比
    const baseline = status.baselineSDNN || 50;
    const current = hrv.sdnn || 0;
    let hrvBarWidth = 100;
    if (current > 0 && baseline > 0) {
      hrvBarWidth = Math.min(100, Math.max(0, (current / baseline) * 100));
    }

    this.setData({
      currentFusion: fusion,
      hrvMetrics: hrv,
      currentStatus: status,

      alertTitle,
      alertDesc,
      alertBgClass,
      alertColorClass,

      aiVerdict,
      aiVerdictClass,

      hrvVerdict,
      hrvVerdictClass,
      mutationColorClass,
      mutationLevel,
      hrvBarWidth,

      trendHighBpm: hrv.bpm > 0 ? hrv.bpm.toFixed(1) : '--',
      trendLowBpm: hrv.bpm > 0 ? hrv.bpm.toFixed(1) : '--',
    });

    // 重绘 AI 柱状图
    this.drawAIBars();
  },

  // ═══════════ 根据 AI 结果码估算概率分布 ═══════════
  // BLE 协议仅传输 ai_result_code，不传原始 5 分类概率。
  // 此函数根据结果码返回柱状图的近似概率值，仅用于可视化。
  estimateProbs(aiCode) {
    switch (aiCode) {
      case 0: return [0.72, 0.08, 0.10, 0.06, 0.04]; // NORMAL
      case 1: return [0.20, 0.45, 0.10, 0.08, 0.17]; // HIGH_MI_HYP
      case 2: return [0.25, 0.10, 0.42, 0.18, 0.05]; // CD_STTC_WARNING
      case 3: return [0.35, 0.15, 0.20, 0.15, 0.15]; // UNCERTAIN
      default: return [0.05, 0.05, 0.05, 0.05, 0.05]; // NOT_AVAILABLE
    }
  },

  // ═══════════ AI 五分类竖条柱状图 ═══════════
  drawAIBars() {
    const query = wx.createSelectorQuery().in(this);
    query.select('#aiBarCanvas')
      .fields({ node: false, size: true })
      .exec((res) => {
        if (!res || !res[0]) return;

        const width = res[0].width;
        const height = res[0].height;

        const ctx = wx.createCanvasContext('aiBarCanvas', this);

        // 背景
        ctx.setFillStyle('#0a0a1a');
        ctx.fillRect(0, 0, width, height);

        if (width < 10 || height < 10) return;

        // 从 aiCode 推估五分类概率分布（ESP32 BLE 协议不传输原始概率，
        // 只传 ai_result_code，此处根据 AI 判定结果估算柱状图展示值）
        const app = getApp();
        const fusion = app.globalData.currentFusion || {};
        const aiCode = fusion.aiCode !== undefined ? fusion.aiCode : 4;

        // 根据 aiCode 估算近似概率分布
        const probs = this.estimateProbs(aiCode);

        const colors = C.AI_CLASS_COLORS;
        const names = C.AI_CLASS_NAMES;

        const barCount = 5;
        const barAreaWidth = width - 40; // 左右留边
        const barWidth = (barAreaWidth / barCount) * 0.5; // 每根柱占一半宽度
        const gap = barAreaWidth / barCount; // 柱间距

        // 柱状图区域
        const chartTop = 30;
        const chartBottom = height - 50;
        const chartHeight = chartBottom - chartTop;

        // 绘制网格
        ctx.setStrokeStyle('rgba(255,255,255,0.06)');
        ctx.setLineWidth(0.5);
        for (let i = 0; i <= 4; i++) {
          const y = chartTop + (chartHeight / 4) * i;
          ctx.beginPath();
          ctx.moveTo(20, y);
          ctx.lineTo(width - 20, y);
          ctx.stroke();
        }

        // 阈值线 (30% 红线, 35% 黄线)
        ctx.setStrokeStyle('rgba(244,67,54,0.4)');
        ctx.setLineWidth(0.8);
        ctx.setLineDash([8, 6]);
        const redY = chartTop + chartHeight * (1 - 0.30);
        ctx.beginPath();
        ctx.moveTo(20, redY);
        ctx.lineTo(width - 20, redY);
        ctx.stroke();
        ctx.setLineDash([]);

        // 绘制柱子
        for (let i = 0; i < barCount; i++) {
          const prob = probs[i] || 0;
          const barH = prob * chartHeight;
          const x = 20 + i * gap + (gap - barWidth) / 2;
          const y = chartBottom - barH;

          // 柱子渐变（纯色替代）
          ctx.setFillStyle(colors[i] || '#888');
          ctx.fillRect(x, y, barWidth, barH);

          // 柱子顶部圆角（用圆弧模拟）
          ctx.beginPath();
          ctx.setFillStyle(colors[i] || '#888');
          ctx.arc(x + barWidth / 2, y, barWidth / 2, Math.PI, 0);
          ctx.fill();

          // 百分比标注
          ctx.setFillStyle('#e0e0e0');
          ctx.setFontSize(11);
          ctx.setTextAlign('center');
          const pctText = (prob * 100).toFixed(0) + '%';
          ctx.fillText(pctText, x + barWidth / 2, y - 6);

          // 底部分类名
          ctx.setFillStyle('#8892a4');
          ctx.setFontSize(10);
          ctx.fillText(names[i], x + barWidth / 2, chartBottom + 18);

          // 超过阈值标记
          if ((i === 1 || i === 4) && prob > 0.30) {
            ctx.setFillStyle('#F44336');
            ctx.setFontSize(12);
            ctx.fillText('⚠️', x + barWidth / 2, chartBottom + 34);
          } else if ((i === 2 || i === 3) && prob > 0.35) {
            ctx.setFillStyle('#FF9800');
            ctx.setFontSize(12);
            ctx.fillText('⚠️', x + barWidth / 2, chartBottom + 34);
          }
        }

        ctx.draw();
      });
  },
});
