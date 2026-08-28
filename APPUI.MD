# HRV2 微信小程序 UI 设计框架

---

## 一、设计总纲

### 1.1 色彩系统（明亮醒目风格）

```
主色板:
  健康绿    #00D68F   正常状态、心率、波形线
  预警橙    #FF9500   黄色警报、运动状态
  警报红    #FF3B30   红色警报、导联脱落

背景色板:
  页面底色  #F2F6FA   浅灰蓝，柔和护眼
  卡片白    #FFFFFF   数据卡片背景
  标题色    #1A1A2E   深色文字
  正文色    #4A4A6A   次级文字
  辅助色    #8E8E9A   说明文字

强调色板:
  电光蓝    #007AFF   AI 相关指标
  活力紫    #AF52DE   HRV 相关指标
  警示黄    #FFCC00   注意提示
```

### 1.2 警报级别色彩映射

| 级别 | 颜色 | 色值 | 含义 |
|------|------|------|------|
| 0 正常 | 健康绿 | `#00D68F` | 一切正常 |
| 1 黄色 | 预警橙 | `#FF9500` | 需要关注 |
| 2 红色 | 警报红 | `#FF3B30` | 立即处理 |

### 1.3 数据分层展示策略

```
第一层（首页首屏）: 心率 + 综合警报 + 关键状态灯
第二层（首页滚动）: SDNN + AI/HRV 双栏判定 + 迷你波形
第三层（详情页）  : 全部指标 + 实时图表
第四层（历史页）  : 数据回看 + 趋势对比
```

---

## 二、页面结构

```
pages/
  home/          首页 — 实时仪表盘
  metrics/       指标 — 全部数据详情
  history/       历史 — 数据回看与对比
```

底部 TabBar: **首页** | **指标** | **历史**

---

## 三、首页设计（home）

首页是用户最常看的页面，**首屏必须展示最重要的信息**，无需滚动即可掌握核心状态。

### 3.1 布局结构

```
┌──────────────────────────────────┐
│  🔵 已连接 · 静息中             │  ← 顶部状态栏（40rpx）
├──────────────────────────────────┤
│                                  │
│         ┌──────────┐            │
│         │   72     │  心跳/分   │  ← 心率大数字（中央最醒目）
│         │          │            │
│         │  🟢正常  │            │  ← 综合警报标签
│         │  ✅就绪  │            │
│         └──────────┘            │
│                                  │
├──────────────┬──────────────────┤
│  🔵 AI 判定  │  🟣 HRV 判定    │  ← 双栏并排
│  正常        │  正常           │
│  NORM >60%  │  突变 12%       │
├──────────────┴──────────────────┤
│  SDNN    45.3 ms    → 稳定     │  ← 简约指标行
│  基线    50.0 ms               │
├──────────────────────────────────┤
│  ▁▂▃▄▅▆▇█▇▆▅▄▃▂▁            │  ← 迷你实时波形（100px高）
├────────────┬──────┬─────────────┤
│ 风险值 8% │ 静息 │ 电极 OK   │  ← 状态指示器行
└────────────┴──────┴─────────────┘
```

### 3.2 组件设计详述

#### 顶部状态栏

```js
数据源: STATUS_EVENT + BLE连接状态
显示内容:
  - BLE 连接状态（已连接/未连接）
  - 静息/运动状态（来自 is_rest）
  - 导联状态（正常/脱落）
```

- 背景色跟随警报级别变化：正常=浅绿底、黄色=浅橙底、红色=浅红底
- 左侧：连接状态圆点 + 文字
- 右侧：静息/运动标签

#### 心率大数字区（核心视觉焦点）

```js
数据源: HRV_METRICS (1Hz)
显示:
  - 心率数字（72pt 大号字体，颜色跟随警报级别）
  - 单位 "心跳/分"
  - 综合警报标签（圆角标签，鲜艳底色白字）
  - 系统就绪指示
```

- 心率数字使用**动态缩放动画**：数值变化时数字微微放大再回弹
- 警报标签：`正常` 绿底 / `黄色预警` 橙底 / `红色警报` 红底，白字
- 背景使用轻微的径向渐变，颜色色跟随警报级别

```css
/* 心率数字 */
.heart-rate {
  font-size: 72pt;
  font-weight: 700;
  color: var(--rate-color);  /* 跟随警报级别 */
  text-shadow: 0 2px 8px rgba(0,0,0,0.1);
  transition: transform 0.3s ease;
}
.heart-rate.pulse {
  animation: ratePop 0.3s ease;
}
@keyframes ratePop {
  0%   { transform: scale(1.0); }
  50%  { transform: scale(1.08); }
  100% { transform: scale(1.0); }
}

/* 警报标签 */
.alert-badge {
  padding: 4rpx 24rpx;
  border-radius: 20rpx;
  font-size: 22rpx;
  color: #FFFFFF;
  font-weight: 600;
}
.alert-badge.normal  { background: #00D68F; }
.alert-badge.yellow  { background: #FF9500; }
.alert-badge.red     { background: #FF3B30; }
```

#### AI / HRV 双栏判定卡

```js
数据源: FUSION_EVENT (事件驱动)
左栏 — AI 判定:
  - ai_alert_level → 颜色灯
  - ai_result_code → 判定文字（映射中文）
其他:
  - risk_x100 → 风险进度条（0-100%）
右栏 — HRV 判定:
  - hrv_alert_level → 颜色灯
  - hrv_result_code → 判定文字
  - mutation_x2 → 突变幅度数字
```

- 两个等宽卡片并排
- 每张卡片顶部：颜色指示灯（实心圆）+ 文字
- AI 卡片使用蓝色系（`#007AFF`）
- HRV 卡片使用紫色系（`#AF52DE`）
- 卡片底部小字显示次要指标（风险值/突变幅度）

```html
<!-- 双栏结构 -->
<view class="dual-cards">
  <view class="judge-card ai-card">
    <view class="card-dot {{aiColor}}"></view>
    <text class="card-label">AI 判定</text>
    <text class="card-result">{{aiResult}}</text>
    <view class="risk-bar">
      <view class="risk-fill" style="width: {{riskPercent}}%"></view>
    </view>
    <text class="card-sub">风险值 {{riskPercent}}%</text>
  </view>
  <view class="judge-card hrv-card">
    <view class="card-dot {{hrvColor}}"></view>
    <text class="card-label">HRV 判定</text>
    <text class="card-result">{{hrvResult}}</text>
    <text class="card-sub">突变 {{mutation}}%</text>
  </view>
</view>
```

#### SDNN 指标行

```js
数据源: HRV_METRICS + STATUS_EVENT
显示:
  - 当前 SDNN 值（大号数字）
  - 基线 SDNN（小字）
  - 趋势箭头（↑ 上升 / ↓ 下降 / → 持平）
```

- 简洁单行展示，左侧数字右侧趋势
- 趋势箭头颜色：上升=绿、下降=橙/红（视幅度）

#### 迷你实时波形

```js
数据源: WAVE (10Hz)
显示:
  - 最近 3 秒波形（300 点）
  - 波形线颜色跟随警报级别
  - 浅色填充面积
```

- Canvas 高度 100px，宽度满屏
- 波形线条 1.5px，下方半透明填充
- 无网格线，保持简洁
- 点击可跳转到全屏波形页

#### 底部状态指示器行

```js
数据源: HRV_METRICS + STATUS_EVENT
显示:
  - 健康风险值（百分比进度环）
  - 运动状态图标（静息/运动）
  - 电极状态图标（OK/脱落）
  - 建议文字（来自 rec_code）
```

- 图标 + 文字并排
- 电极脱落时红色高亮闪烁

### 3.3 首页数据更新频率

| 数据项 | 来源 | 更新频率 | 动画 |
|--------|------|----------|------|
| 心率数字 | HRV_METRICS | 1Hz | 缩放弹跳 |
| 警报级别 | FUSION_EVENT | 事件驱动 | 渐变过渡 |
| SDNN | HRV_METRICS | 1Hz | 平滑过渡 |
| AI/HRV判定 | FUSION_EVENT | 事件驱动 | 渐入 |
| 风险值 | HRV_METRICS | 1Hz | 进度条动画 |
| 迷你波形 | WAVE | 10Hz | 实时滚动 |
| 状态灯 | STATUS_EVENT | 事件驱动 | 无动画 |

---

## 四、指标详情页设计（metrics）

展示所有 BLE 接收到的数据，实时更新，数据自动保存。

### 4.1 布局结构

```
┌──────────────────────────────────┐
│  指标详情                       │  ← 导航栏
├──────────────────────────────────┤
│  心率变异性 (HRV)              │  ← 分组标题
│  ┌───────────┬───────────┐     │
│  │ BPM       │ IBI       │     │  ← 2列网格
│  │ 72.5      │ 827 ms    │     │
│  ├───────────┼───────────┤     │
│  │ SDNN      │ RMSSD     │     │
│  │ 45.3 ms   │ 38.7 ms   │     │
│  ├───────────┼───────────┤     │
│  │ SDSD      │ PNN20     │     │
│  │ 32.1 ms   │ 35%       │     │
│  ├───────────┼───────────┤     │
│  │ PNN50     │ 突变幅度  │     │
│  │ 12%       │ 12.5%     │     │
│  └───────────┴───────────┘     │
├──────────────────────────────────┤
│  AI 模型输出                    │  ← 分组标题
│  ┌─────────────────────────┐   │
│  │ 综合风险值    ████░░  8% │   │  ← 进度条
│  │ 类别概率                  │   │
│  │ NORM ██████████ 65%     │   │
│  │ MI   ██          8%     │   │
│  │ STTC ███        12%     │   │
│  │ CD   ████       15%     │   │
│  │ HYP  ▏           0%     │   │
│  └─────────────────────────┘   │
├──────────────────────────────────┤
│  融合决策                       │  ← 分组标题
│  ┌─────────────────────────┐   │
│  │ 最终警报    🟢 正常     │   │
│  │ AI 判定     🟢 正常     │   │
│  │ HRV 判定    🟢 正常     │   │
│  │ 运动状态    静息        │   │
│  │ 建议        一切正常    │   │
│  └─────────────────────────┘   │
├──────────────────────────────────┤
│  设备状态                       │  ← 分组标题
│  ┌─────────────────────────┐   │
│  │ 系统就绪     ✅         │   │
│  │ 电极状态     ✅ 正常    │   │
│  │ 基线 SDNN   50.0 ms    │   │
│  └─────────────────────────┘   │
└──────────────────────────────────┘
```

### 4.2 数据自动保存机制

```js
// 每秒保存一次快照到本地存储
class DataStore {
  constructor() {
    this.buffer = [];           // 内存缓冲区（最近1分钟）
    this.storageKey = 'hrv_records';
  }

  // 每秒由 HRV_METRICS 触发
  append(hrvData, fusionData, statusData) {
    const snapshot = {
      ts: Date.now(),
      bpm: hrvData.bpm,
      sdnn: hrvData.sdnn,
      rmssd: hrvData.rmssd,
      pnn50: hrvData.pnn50,
      healthRisk: hrvData.healthRisk,
      mutation: hrvData.mutation,
      finalAlert: fusionData.finalAlertLevel,
      aiAlert: fusionData.aiAlertLevel,
      hrvAlert: fusionData.hrvAlertLevel,
      isRest: statusData.isRest,
    };

    this.buffer.push(snapshot);

    // 每 60 条（约1分钟）刷入 Storage
    if (this.buffer.length >= 60) {
      this.flush();
    }
  }

  flush() {
    if (this.buffer.length === 0) return;

    const key = `${this.storageKey}_${this.dateKey()}`;
    const existing = wx.getStorageSync(key) || [];
    wx.setStorageSync(key, existing.concat(this.buffer));
    this.buffer = [];
  }

  dateKey() {
    const d = new Date();
    return `${d.getFullYear()}-${String(d.getMonth()+1).padStart(2,'0')}-${String(d.getDate()).padStart(2,'0')}`;
  }

  // 每小时自动清理超过7天的旧数据
  scheduleCleanup() {
    const cutoff = Date.now() - 7 * 86400000;
    wx.getStorageInfoSync().keys
      .filter(k => k.startsWith('hrv_records_'))
      .forEach(k => {
        const dateStr = k.replace('hrv_records_', '');
        if (new Date(dateStr).getTime() < cutoff) {
          wx.removeStorageSync(k);
        }
      });
  }
}
```

### 4.3 存储策略

| 项目 | 策略 |
|------|------|
| 采样频率 | 每 1 秒一条（与 HRV_METRICS 同步） |
| 内存缓冲 | 60 条（1 分钟），满后批量写入 |
| 存储格式 | 按天分 Key：`hrv_records_2026-05-13` |
| 保留天数 | 7 天，超期自动清理 |
| 波形数据 | 不存储（数据量太大，仅实时显示） |
| 预估日存储 | ~150KB/天（60条/分 × 60分 × 24时 × 150B/条） |

> 数据存储使用微信小程序的 `wx.setStorageSync`，每个 key 最大支持 1MB，按天分 Key 可以满足需求且避免单 Key 过大。

---

## 五、历史回看页设计（history）

### 5.1 布局结构

```
┌──────────────────────────────────┐
│  历史数据                       │  ← 导航栏
├──────────────────────────────────┤
│  [ 5月11日 ] [ 5月12日 ] [今天 ]│  ← 日期快速切换（横向滚动）
├──────────────────────────────────┤
│  时段选择：[全部] [上午] [下午] │  ← 时段过滤
├──────────────────────────────────┤
│                                  │
│    心率趋势                      │  ← 折线图
│    72 ┤         ╱╲              │
│    70 ┤    ╱╲╱╱  ╲    ╱╲      │
│    68 ┤──╱       ╲──╱  ╲──   │
│    66 ┤                     ╲─ │
│       ├─────────────────────    │
│       09:00  10:00  11:00  ... │
│                                  │
├──────────────────────────────────┤
│                                  │
│    SDNN 趋势                     │  ← 折线图
│    50 ┤  ╱╲       ╱╲           │
│    45 ┤ ╱  ╲     ╱  ╲          │
│    40 ┤╱    ╲╲╱╱    ╲         │
│    35 ┤              ╲╲───    │
│       ├─────────────────────    │
│       09:00  10:00  11:00  ... │
│                                  │
├──────────────────────────────────┤
│                                  │
│    警报对比                      │
│  ┌─────────────────────────┐   │
│  │ 时段      │AI │HRV│最终 │   │  ← 时间线/事件列表
│  │ 09:00-10: │🟢 │🟢 │🟢  │   │
│  │ 10:15-10: │🟡 │🟢 │🟡  │   │
│  │ 11:30-12: │🔴 │🟡 │🔴  │   │
│  └─────────────────────────┘   │
│                                  │
└──────────────────────────────────┘
```

### 5.2 图表设计

#### 心率趋势图（Canvas）

```js
// 数据: 从 Storage 读取，按时间聚合
// X轴: 时间（自动format：<1h 显示分钟，<1d 显示小时，>1d 显示日期）
// Y轴: BPM，范围自适应（min-5 ~ max+5）
// 线条: 健康绿 #00D68F，2px 宽
// 告警区域: Y轴 >90 淡橙底色（运动区域）
```

#### SDNN 趋势图

```js
// 同时画两条线:
//   - SDNN 当前值（实线，活力紫 #AF52DE）
//   - 基线值    （虚线，浅灰 #CCC）
// 突变区域: SDNN 低于基线 40% 的区域淡橙底色
//           SDNN 低于基线 70% 的区域淡红底色
```

#### 警报时间线

```js
// 显示当日所有警报级别变化事件
// 每条: 时间段 + AI灯 + HRV灯 + 综合灯
// 颜色灯: 🟢绿 🟡黄 🔴红 三色圆点
// 点击某条可展开查看当时的详细数据
```

### 5.3 数据对比功能

```js
// 用户可选择两个时间段进行对比
功能入口: 历史页顶部 [对比] 按钮

对比模式:
  1. 选择日期 A → 选择日期 B
  2. 并排显示两个时间段的:
     - 平均心率
     - 平均 SDNN
     - 警报次数统计
     - 心率分布直方图（柱状图）
```

---

## 六、警报通知设计

### 6.1 警报触发时

```
┌──────────────────────────────────┐
│  ⚠️  心率变异性异常            │  ← 小程序内弹窗
│                                  │
│  SDNN 较基线下降 52%            │
│  AI 判定: 黄色预警             │
│  HRV 判定: 黄色预警            │
│                                  │
│  建议: 适当休息，持续监测      │
│                                  │
│         [知道了]  [查看详情]    │
└──────────────────────────────────┘
```

- 黄色预警：弹窗提醒，橙色主题
- 红色警报：全屏遮罩 + 震动（`wx.vibrateLong()`）+ 持续提醒直到用户确认
- 导联脱落：Toast 提示 + 首页电极图标红色闪烁

### 6.2 警报级别变化时的视觉过渡

```css
/* 首页背景色跟随警报级别渐变 */
.home-container {
  transition: background-color 1.5s ease;
}
.home-container.normal { background: linear-gradient(180deg, #F2F6FA, #E8F5E9); }
.home-container.yellow { background: linear-gradient(180deg, #FFF8E1, #FFF3E0); }
.home-container.red    { background: linear-gradient(180deg, #FFEBEE, #FCE4EC); }
```

---

## 七、组件树总览

```
App
├── TabBar
│   ├── 首页 (home)
│   ├── 指标 (metrics)
│   └── 历史 (history)
│
├── home/
│   ├── StatusBar          ← 连接状态 + 静息/运动
│   ├── HeartRateCard      ← 心率大数字 + 警报标签
│   ├── DualJudgeCards     ← AI判定 / HRV判定 双栏
│   ├── SDNNRow            ← SDNN + 基线 + 趋势
│   ├── MiniWaveform       ← 3秒迷你波形
│   └── IndicatorRow       ← 风险值/状态灯/建议
│
├── metrics/
│   ├── HRVGrid            ← 2×4 指标网格
│   ├── AIProbBars         ← AI 类别概率条
│   ├── FusionSummary      ← 融合决策摘要
│   ├── DeviceStatus       ← 设备状态列表
│   └── DataSaveService    ← 后台自动保存
│
├── history/
│   ├── DatePicker         ← 日期横滑选择
│   ├── TimeFilter         ← 时段过滤
│   ├── BPMChart           ← 心率趋势 Canvas
│   ├── SDNNChart          ← SDNN 趋势 Canvas
│   ├── AlertTimeline      ← 警报变化时间线
│   └── ComparePanel       ← 双时段对比
│
└── common/
    ├── AlertBadge          ← 警报级别标签组件
    ├── ColorDot            ← 颜色指示灯
    ├── ProgressBar         ← 通用进度条
    └── ChartBase           ← Canvas 图表基类
```

---

## 八、数据流图

```
BLE Notify
    │
    ├── WAVE (10Hz) ──→ waveData[] ──→ MiniWaveform (首页)
    │                              ──→ 全屏波形 (待扩展)
    │
    ├── HRV_METRICS (1Hz) ──→ HeartRateCard, SDNNRow, HRVGrid
    │                    ──→ DataStore.append() → Storage
    │
    ├── STATUS_EVENT ──→ StatusBar, IndicatorRow, DeviceStatus
    │
    └── FUSION_EVENT ──→ DualJudgeCards, FusionSummary, AlertBadge
                     ──→ 警报通知弹窗
                     ──→ 首页背景色过渡
```

---

## 九、关键交互说明

| 交互 | 触发方式 | 响应 |
|------|----------|------|
| 查看全屏波形 | 点击迷你波形 | 跳转波形全屏页（横屏，实时滚动） |
| 查看指标说明 | 点击指标数值 | 弹出指标含义说明浮层 |
| 切换日期 | 滑动日期栏 | 刷新历史图表 |
| 对比模式 | 点击"对比"按钮 | 进入双时段选择 |
| 确认红色警报 | 点击弹窗按钮 | 关闭弹窗，重置警报状态 |
| 导出数据 | 历史页"导出" | 生成 CSV 并分享/复制 |
| 清理旧数据 | 设置页入口 | 确认后清除7天前数据 |

---

## 十、技术实现建议

### 图表库

推荐使用 **ECharts for 微信小程序**（`echarts-for-weixin`），支持：
- 折线图（心率/SDNN 趋势）
- 进度条（风险值）
- 时间轴（警报事件）

### 性能注意

- 迷你波形用 Canvas 2D 直接绘制（数据量小，无需 ECharts）
- 历史图表首次加载时对数据做降采样（>1000 点时取平均值，最多展示 200 点）
- `setData` 调用限频：指标页面的 2×4 网格中，每个数字独立 setData（减少 diff 开销）
- Storage 写入采用批量策略（缓冲区攒够 60 条再刷盘），避免频繁 I/O

### 数据降采样算法

```js
function downsample(data, maxPoints = 200) {
  if (data.length <= maxPoints) return data;

  const bucketSize = Math.ceil(data.length / maxPoints);
  const result = [];

  for (let i = 0; i < data.length; i += bucketSize) {
    const bucket = data.slice(i, i + bucketSize);
    // 每个桶取平均值
    const avg = bucket.reduce((s, d) => s + d.sdnn, 0) / bucket.length;
    result.push({ ...bucket[Math.floor(bucket.length / 2)], sdnn: avg });
  }

  return result;
}
```
