# HRV2 微信小程序实施计划

> **Goal:** 基于 ESP32_ECG_Monitor BLE 设备，构建心电监测微信小程序，实时展示 ECG 波形、HRV 指标和 AI 诊断结果。

**Architecture:** 微信小程序原生框架，BLE 通过 wx API 接收 4 种二进制包，全局 globalData 管理状态，3 个页面通过 getApp() 共享数据。

**Tech Stack:** 微信小程序原生 (WXML + WXSS + JS)、Canvas 2D 绘图

## 任务分解

### Task 1: 项目骨架
- 创建 APP 目录结构和 app.js / app.json / app.wxss
- 全局变量定义、窗口配置、深色主题变量

### Task 2: 工具模块
- utils/ble-constants.js — UUID + 枚举码映射表
- utils/ble-parser.js — 4 种二进制包解析器
- utils/wave-buffer.js — 波形环形缓冲区

### Task 3: 仪表盘页
- BLE 连接栏 + 设备搜索面板
- 状态标签行 + 预警横幅
- 心率大字 + 6 指标卡片网格
- 可折叠实时波形 Canvas
- 底部导航按钮

### Task 4: 诊断详情页
- 融合决策结论区
- AI 五分类竖条柱状图
- HRV 基线对比区
- 趋势概要区

### Task 5: 历史趋势页（占位）

## 依赖关系

```
Task 1 (骨架) ──→ Task 2 (工具) ──→ Task 3 (仪表盘)
                              ──→ Task 4 (详情)
                              ──→ Task 5 (历史)
```
Task 3/4/5 可并行开发。
