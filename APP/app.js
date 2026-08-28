const { parsePacket } = require('./utils/ble-parser');
const C = require('./utils/ble-constants');
const dataLogger = require('./utils/data-logger');

App({
  onLaunch() {
    // 初始化 BLE 适配器
    this.initBluetooth();
  },

  // ╔══════════════════════════════════════════════╗
  // ║  全局数据                                    ║
  // ╚══════════════════════════════════════════════╝

  globalData: {
    // BLE 连接
    connected: false,
    connecting: false,
    searching: false,
    deviceId: '',
    deviceName: '',
    rssi: 0,
    _reconnectTimer: null,   // 后台重连定时器引用
    _reconnectAttempts: 0,   // 重连尝试次数

    // 系统状态 (STATUS_EVENT)
    currentStatus: {
      ready: false,
      leadOff: false,
      isRest: true,
      baselineSDNN: 0,
    },

    // 融合决策 (FUSION_EVENT)
    currentFusion: {
      finalAlertLevel: 0,
      state: 'REST',
      aiAlertLevel: 0,
      aiCode: 4,      // NOT_AVAILABLE
      hrvAlertLevel: 0,
      hrvCode: 4,     // BASELINE_INIT
      recCode: 7,     // LEAD_OFF
    },

    // HRV 指标 (HRV_METRICS)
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

    // 波形数据
    wavePoints: [],
  },

  // ╔══════════════════════════════════════════════╗
  // ║  BLE 初始化                                 ║
  // ╚══════════════════════════════════════════════╝

  initBluetooth() {
    console.log('[BLE] ========== 初始化蓝牙适配器 ==========');
    const sysInfo = wx.getSystemInfoSync();
    console.log('[BLE] 平台:', sysInfo.platform, '| 微信版本:', sysInfo.version, '| SDK版本:', sysInfo.SDKVersion);

    wx.openBluetoothAdapter({
      success: () => {
        console.log('[BLE] 蓝牙适配器打开成功');
      },
      fail: (err) => {
        console.error('[BLE] 打开蓝牙适配器失败:', JSON.stringify(err));
        wx.showToast({ title: '请打开蓝牙', icon: 'none' });
      }
    });

    // 监听蓝牙状态变化
    wx.onBluetoothAdapterStateChange((res) => {
      console.log('[BLE] 蓝牙适配器状态变化 — available:', res.available, '| discovering:', res.discovering);
      if (!res.available) {
        this.setConnectionState(false);
        wx.showToast({ title: '蓝牙已关闭', icon: 'none' });
      }
    });

    // 监听 BLE 连接状态
    wx.onBLEConnectionStateChange((res) => {
      console.log('[BLE] 设备连接状态变化 — connected:', res.connected, '| deviceId:', res.deviceId);
      if (!res.connected) {
        console.log('[BLE] 设备断开，尝试自动重连...');
        this.setConnectionState(false);
        if (this.globalData.deviceId) {
          this.reconnectDevice();
        }
      }
    });

    // 全局 BLE 数据监听（只注册一次）
    wx.onBLECharacteristicValueChange((res) => {
      this.handleBLEData(res.value);
    });
  },

  // ╔══════════════════════════════════════════════╗
  // ║  设备搜索                                    ║
  // ╚══════════════════════════════════════════════╝

  searchDevices(callback) {
    const devices = [];
    let autoConnectAttempted = false; // 防止同一轮搜索中重复 auto-connect

    console.log('[BLE] ========== searchDevices 开始 ==========');

    // 取消任何正在运行的后台重连（避免与自动连接冲突）
    this.cancelReconnect();

    // 清理旧的搜索状态和监听器
    wx.stopBluetoothDevicesDiscovery();
    wx.offBluetoothDeviceFound();
    this.globalData.searching = true;
    console.log('[BLE] 已清理旧状态，searching=true');

    // ═══════════════════════════════════════════
    // 第 1 步：检查系统蓝牙中已连接的设备
    // 如找到则自动连接，仅尝试一次
    // ═══════════════════════════════════════════
    console.log('[BLE] 第1步：查询系统已连接设备...');
    wx.getConnectedBluetoothDevices({
      services: [C.SERVICE_UUID],
      success: (res) => {
        console.log('[BLE] getConnectedBluetoothDevices(按UUID) 返回:', res.devices.length, '个设备');
        if (res.devices && res.devices.length > 0) {
          const target = res.devices.find(d =>
            (d.name || d.localName || '') === C.DEVICE_NAME
          ) || res.devices[0];
          console.log('[BLE] 匹配目标设备:', target.deviceId, 'name:', target.name || target.localName);

          if (!autoConnectAttempted) {
            autoConnectAttempted = true;
            console.log('[BLE] → 自动连接（第1次尝试）');
            this.connectDevice(
              target.deviceId,
              target.name || target.localName || C.DEVICE_NAME,
              target.RSSI,
              (failedDevice) => {
                // 自动连接失败 → 将设备加入列表供手动点击
                console.log('[BLE] 自动连接失败，将设备加入列表');
                failedDevice._fromSystem = true;
                failedDevice._autoFailed = true;
                if (!devices.find(d => d.deviceId === failedDevice.deviceId)) {
                  devices.push(failedDevice);
                  if (callback) callback([...devices]);
                }
              }
            );
          }
        } else {
          console.log('[BLE] 按UUID未找到，尝试全量查询...');
          wx.getConnectedBluetoothDevices({
            success: (res2) => {
              console.log('[BLE] getConnectedBluetoothDevices(全量) 返回:', res2.devices.length, '个设备');
              const target = (res2.devices || []).find(d =>
                (d.name || d.localName || '') === C.DEVICE_NAME
              );
              if (target) {
                console.log('[BLE] 全量匹配到:', target.deviceId);
                if (!autoConnectAttempted) {
                  autoConnectAttempted = true;
                  console.log('[BLE] → 自动连接（全量匹配）');
                  this.connectDevice(
                    target.deviceId,
                    target.name || target.localName || C.DEVICE_NAME,
                    target.RSSI,
                    (failedDevice) => {
                      console.log('[BLE] 自动连接失败，将设备加入列表');
                      failedDevice._fromSystem = true;
                      failedDevice._autoFailed = true;
                      if (!devices.find(d => d.deviceId === failedDevice.deviceId)) {
                        devices.push(failedDevice);
                        if (callback) callback([...devices]);
                      }
                    }
                  );
                }
              } else {
                console.log('[BLE] 全量查询也未找到 ESP32 设备');
              }
            },
            fail: (err) => {
              console.warn('[BLE] 全量查询失败:', JSON.stringify(err));
            }
          });
        }
      },
      fail: (err) => {
        console.warn('[BLE] getConnectedBluetoothDevices 失败:', JSON.stringify(err));
      }
    });

    // ═══════════════════════════════════════════
    // 第 2 步：注册广播发现监听（扫描正在广播的设备）
    // ═══════════════════════════════════════════
    console.log('[BLE] 第2步：注册 onBluetoothDeviceFound 监听器');
    wx.onBluetoothDeviceFound((res) => {
      console.log('[BLE] 发现设备:', res.devices.length, '个');
      res.devices.forEach((device) => {
        const name = device.name || device.localName || '';
        console.log('[BLE]   — deviceId:', device.deviceId, 'name:', name, 'RSSI:', device.RSSI);
        if (name === C.DEVICE_NAME) {
          console.log('[BLE]   ✅ 匹配到 ESP32! RSSI:', device.RSSI);
          device._fromSystem = false;
          if (!devices.find(d => d.deviceId === device.deviceId)) {
            devices.push(device);
            if (callback) callback([...devices]);
          }
        }
      });
    });

    // ═══════════════════════════════════════════
    // 第 3 步：开始扫描
    // ═══════════════════════════════════════════
    console.log('[BLE] 第3步：启动 BLE 扫描（无 services 过滤）');
    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: false,
      success: () => {
        console.log('[BLE] ✅ BLE 扫描已启动');
      },
      fail: (err) => {
        console.error('[BLE] ❌ 启动扫描失败:', JSON.stringify(err));
        wx.showModal({
          title: '蓝牙扫描失败',
          content: '请依次确认：\n① 手机蓝牙已开启\n② 微信已授予"定位"权限（安卓蓝牙扫描必需）\n③ ESP32 设备未休眠',
          showCancel: false,
          confirmText: '知道了'
        });
      }
    });
  },

  stopSearch() {
    console.log('[BLE] stopSearch — 停止扫描和监听');
    wx.stopBluetoothDevicesDiscovery();
    wx.offBluetoothDeviceFound();
    this.globalData.searching = false;
  },

  // ╔══════════════════════════════════════════════╗
  // ║  设备连接                                    ║
  // ╚══════════════════════════════════════════════╝

  connectDevice(deviceId, name, rssi, onFailed) {
    console.log('[BLE] ========== connectDevice 开始 ==========');
    console.log('[BLE] deviceId:', deviceId);
    console.log('[BLE] name:', name);
    console.log('[BLE] rssi:', rssi);
    console.log('[BLE] 当前状态 — connected:', this.globalData.connected, 'connecting:', this.globalData.connecting, 'searching:', this.globalData.searching);

    this.globalData.connecting = true;
    // 注意：不在此处设 searching=false
    // - 自动连接场景：searchDevices 设了 true，连接失败后 BLE 扫描仍在跑，需保持 searching=true
    // - 手动点击场景：onDeviceTap → stopSearch 已设 false
    // searching 由 stopSearch / setConnectionState 统一管理

    wx.stopBluetoothDevicesDiscovery();

    console.log('[BLE] 调用 wx.createBLEConnection...');
    wx.createBLEConnection({ deviceId, timeout: 10000 })
      .then(() => {
        console.log('[BLE] createBLEConnection 成功');

        this.globalData.deviceId = deviceId;
        this.globalData.deviceName = name || 'ESP32_ECG_Monitor';
        this.globalData.rssi = rssi || 0;

        // 请求最大 MTU
        console.log('[BLE] 设置 MTU=185...');
        return wx.setBLEMTU({ deviceId, mtu: 185 });
      })
      .then(() => {
        console.log('[BLE] MTU 设置完成，获取 services...');
        return wx.getBLEDeviceServices({ deviceId });
      })
      .then((res) => {
        console.log('[BLE] 获取到 services:', res.services.length, '个');
        console.log('[BLE] services:', JSON.stringify(res.services.map(s => s.uuid)));

        // 找到我们的 service
        const service = res.services.find(s => s.uuid.toLowerCase() === C.SERVICE_UUID.toLowerCase());
        if (!service) throw new Error('Service not found');

        const svcId = service.uuid; // 保存 serviceId，后续订阅需要用
        console.log('[BLE] 找到目标 service:', svcId);

        // 获取该 service 下的特征值，把 serviceId 一起传下去
        return wx.getBLEDeviceCharacteristics({ deviceId, serviceId: svcId })
          .then(charRes => ({ charRes, svcId }));
      })
      .then(({ charRes, svcId }) => {
        console.log('[BLE] 获取到 characteristics:', charRes.characteristics.length, '个');
        console.log('[BLE] characteristics:', JSON.stringify(charRes.characteristics.map(c => ({ uuid: c.uuid, props: c.properties }))));

        // 订阅三个特征值的 notify
        const charIds = [
          C.HRV_CHAR_UUID.toLowerCase(),
          C.WAVEFORM_CHAR_UUID.toLowerCase(),
          C.STATUS_CHAR_UUID.toLowerCase()
        ];

        const subscribePromises = charRes.characteristics
          .filter(c => charIds.includes(c.uuid.toLowerCase()))
          .filter(c => c.properties && c.properties.notify)
          .map(c => {
            console.log('[BLE] 订阅 notify:', c.uuid, '| serviceId:', svcId);
            return wx.notifyBLECharacteristicValueChange({
              deviceId,
              serviceId: svcId,       // ← 使用上游获取的 serviceId
              characteristicId: c.uuid,
              state: true
            });
          });

        if (subscribePromises.length === 0) {
          console.warn('[BLE] 没有可订阅的特征值！');
        }

        return Promise.all(subscribePromises);
      })
      .then(() => {
        console.log('[BLE] ========== 连接 + 订阅全部完成 ==========');
        this.setConnectionState(true);
      })
      .catch((err) => {
        console.error('[BLE] ========== 连接失败 ==========');
        console.error('[BLE] 错误对象:', JSON.stringify(err));
        console.error('[BLE] err.errMsg:', err.errMsg);
        console.error('[BLE] err.errCode:', err.errCode);
        this.globalData.connecting = false;

        // ═══════════════════════════════════════════
        // 关键：如果 createBLEConnection 已成功（deviceId 已设置），
        // 但后续步骤（MTU/service/订阅）失败，必须关闭连接！
        // 否则 BLE 连接泄漏，下次 createBLEConnection 会报 "already connect"
        // ═══════════════════════════════════════════
        if (this.globalData.deviceId) {
          console.log('[BLE] ⚠️ 连接已建立但后续失败，关闭连接防止泄漏');
          wx.closeBLEConnection({ deviceId: this.globalData.deviceId });
          this.globalData.deviceId = '';
          this.globalData.deviceName = '';
        }

        // 判断错误类型
        const errMsg = (err.errMsg || '').toLowerCase();
        console.log('[BLE] 错误消息(小写):', errMsg);

        if (errMsg.includes('already') || errMsg.includes('connected') || errMsg.includes('busy') || errMsg.includes('peer')) {
          console.log('[BLE] → 判定为：系统蓝牙占用');
          wx.showModal({
            title: '连接失败：系统蓝牙占用',
            content: '该设备已被手机系统蓝牙占用。\n\n⚠️ 请在手机「设置 → 蓝牙」中点击 ESP32_ECG_Monitor 旁的 ⚙️ 图标 → 选择「取消配对」或「忽略此设备」\n\n仅"断开连接"不够，Android 会自动重连已配对设备。',
            showCancel: false,
            confirmText: '知道了'
          });
          if (onFailed) onFailed({ deviceId, name, rssi });
        } else if (errMsg.includes('timeout')) {
          console.log('[BLE] → 判定为：连接超时');
          wx.showModal({
            title: '连接超时',
            content: '请确认 ESP32 设备已上电且蓝牙已开启，处于连接范围内。',
            showCancel: false,
            confirmText: '重试'
          });
          if (onFailed) onFailed({ deviceId, name, rssi });
        } else if (errMsg.includes('not found') || errMsg.includes('invalid')) {
          console.log('[BLE] → 判定为：设备不可用');
          wx.showToast({ title: '设备不可用，请重新搜索', icon: 'none' });
          if (onFailed) onFailed({ deviceId, name, rssi });
        } else {
          // 包括之前的 serviceId undefined 这类错误
          console.log('[BLE] → 判定为：其他错误（已清理连接）');
          wx.showToast({ title: '连接失败，请重试', icon: 'none' });
          if (onFailed) onFailed({ deviceId, name, rssi });
        }
      });
  },

  disconnectDevice() {
    console.log('[BLE] ========== 手动断开设备 ==========');
    // 取消后台重连（如果有的话）
    this.cancelReconnect();
    if (this.globalData.deviceId) {
      console.log('[BLE] closeBLEConnection:', this.globalData.deviceId);
      wx.closeBLEConnection({ deviceId: this.globalData.deviceId });
      this.globalData.deviceId = '';
      this.globalData.deviceName = '';
      this.globalData.searching = false;
      this.setConnectionState(false);
    }
  },

  reconnectDevice() {
    if (!this.globalData.deviceId) {
      console.log('[BLE] reconnectDevice — deviceId 为空，跳过');
      return;
    }

    const gd = this.globalData;
    const MAX_RETRIES = 5;

    if (gd._reconnectAttempts >= MAX_RETRIES) {
      console.log('[BLE] 重连已达最大次数(' + MAX_RETRIES + ')，停止。请手动重新搜索');
      wx.showToast({ title: '自动重连失败，请手动搜索设备', icon: 'none', duration: 3000 });
      gd.deviceId = '';
      gd._reconnectAttempts = 0;
      return;
    }

    gd._reconnectAttempts++;
    const deviceId = gd.deviceId;
    console.log('[BLE] 自动重连 第' + gd._reconnectAttempts + '/' + MAX_RETRIES + '次 — deviceId:', deviceId);

    wx.createBLEConnection({ deviceId, timeout: 10000 })
      .then(() => {
        console.log('[BLE] 重连成功！');
        gd._reconnectAttempts = 0;
        return wx.setBLEMTU({ deviceId, mtu: 185 });
      })
      .then(() => {
        console.log('[BLE] 重连 MTU + 订阅恢复');
        this.setConnectionState(true);
      })
      .catch((err) => {
        const errMsg = (err.errMsg || '').toLowerCase();
        console.warn('[BLE] 重连失败:', errMsg);

        // 系统占用 → 重连永远不会成功，直接放弃
        if (errMsg.includes('already') || errMsg.includes('connected') || errMsg.includes('busy')) {
          console.log('[BLE] 系统占用，停止重连。请取消配对后重新搜索');
          wx.showModal({
            title: '重连失败：系统蓝牙占用',
            content: 'ESP32 被手机系统蓝牙占用，自动重连无法继续。\n\n请在「设置 → 蓝牙」中取消配对 ESP32_ECG_Monitor，然后返回小程序重新搜索连接。',
            showCancel: false,
            confirmText: '知道了',
            success: () => {
              gd.deviceId = '';
              gd._reconnectAttempts = 0;
            }
          });
          return; // 停止重连
        }

        // 其他错误 → 继续重试
        console.log('[BLE] ' + (MAX_RETRIES - gd._reconnectAttempts) + '次重试机会剩余，3秒后...');
        gd._reconnectTimer = setTimeout(() => this.reconnectDevice(), 3000);
      });
  },

  /** 取消所有后台重连 */
  cancelReconnect() {
    if (this.globalData._reconnectTimer) {
      clearTimeout(this.globalData._reconnectTimer);
      this.globalData._reconnectTimer = null;
    }
    this.globalData._reconnectAttempts = 0;
    console.log('[BLE] 后台重连已取消');
  },

  // ╔══════════════════════════════════════════════╗
  // ║  连接状态更新                                ║
  // ╚══════════════════════════════════════════════╝

  setConnectionState(connected) {
    console.log('[BLE] setConnectionState — connected:', connected);
    this.globalData.connected = connected;
    this.globalData.connecting = false;
    this.globalData.searching = false;

    if (connected) {
      dataLogger.startSession();
      this.getRSSI();
    } else {
      dataLogger.endSession();
    }
  },

  getRSSI() {
    if (!this.globalData.connected) return;
    wx.getBLEDeviceRSSI({ deviceId: this.globalData.deviceId })
      .then((res) => {
        this.globalData.rssi = res.RSSI;
      })
      .catch(() => {});
  },

  // ╔══════════════════════════════════════════════╗
  // ║  BLE 数据处理                                ║
  // ╚══════════════════════════════════════════════╝

  handleBLEData(buffer) {
    const result = parsePacket(buffer);
    if (!result) {
      console.warn('[BLE] handleBLEData — 解析失败，buffer长度:', buffer.byteLength);
      return;
    }

    // 每 50 包打印一次统计，避免刷屏
    if (!this._pktCount) this._pktCount = { wave: 0, hrv: 0, status: 0, fusion: 0 };
    this._pktCount[result.category] = (this._pktCount[result.category] || 0) + 1;
    const total = Object.values(this._pktCount).reduce((a, b) => a + b, 0);
    if (total % 50 === 1) {
      console.log('[BLE] 数据包统计 — wave:', this._pktCount.wave,
        'hrv:', this._pktCount.hrv, 'status:', this._pktCount.status,
        'fusion:', this._pktCount.fusion, '总计:', total);
    }

    // ═══════════════════════════════════════════
    // 每 30 秒打印数据摘要（BPM/SDNN 范围 + 趋势）
    // ═══════════════════════════════════════════
    if (!this._statsWindow) {
      this._statsWindow = { bpm: [], sdnn: [], rmssd: [], mutation: [], startTime: Date.now() };
    }
    if (result.category === 'hrv' && result.data.bpm > 0) {
      this._statsWindow.bpm.push(result.data.bpm);
      this._statsWindow.sdnn.push(result.data.sdnn);
      this._statsWindow.rmssd.push(result.data.rmssd);
      this._statsWindow.mutation.push(result.data.mutation);
    }
    if (Date.now() - this._statsWindow.startTime > 30000) {
      const sw = this._statsWindow;
      const range = (arr) => arr.length > 0
        ? [Math.min(...arr).toFixed(1), Math.max(...arr).toFixed(1)]
        : ['--', '--'];
      const avg = (arr) => arr.length > 0
        ? (arr.reduce((a, b) => a + b, 0) / arr.length).toFixed(1)
        : '--';
      const bpmR = range(sw.bpm), sdnnR = range(sw.sdnn);
      console.log('[STATS] ═══ 30秒摘要 ═══',
        '| 样本:', sw.bpm.length,
        '| BPM:', bpmR[0] + '~' + bpmR[1], '均值:', avg(sw.bpm),
        '| SDNN:', sdnnR[0] + '~' + sdnnR[1], '均值:', avg(sw.sdnn),
        '| RMSSD均值:', avg(sw.rmssd),
        '| 突变均值:', avg(sw.mutation) + '%');
      this._statsWindow = { bpm: [], sdnn: [], rmssd: [], mutation: [], startTime: Date.now() };
    }

    const gd = this.globalData;

    switch (result.category) {
      case 'wave':
        this.appendWavePoints(result.data.points);
        break;

      case 'hrv':
        gd.hrvMetrics = {
          bpm: result.data.bpm,
          ibi: result.data.ibi,
          sdnn: result.data.sdnn,
          sdsd: result.data.sdsd,
          rmssd: result.data.rmssd,
          pnn20: result.data.pnn20,
          pnn50: result.data.pnn50,
          healthRisk: result.data.healthRisk,
          mutation: result.data.mutation,
        };
        // 数值日志 + 持久化记录 (每秒1条，直接打)
        console.log('[DATA] HRV | BPM:', result.data.bpm.toFixed(1),
          '| SDNN:', result.data.sdnn.toFixed(1),
          '| RMSSD:', result.data.rmssd.toFixed(1),
          '| PNN50:', (result.data.pnn50 * 100).toFixed(0) + '%',
          '| 突变:', result.data.mutation.toFixed(1) + '%',
          '| 风险:', (result.data.healthRisk * 100).toFixed(0) + '%');
        dataLogger.record('hrv', result.data);
        break;

      case 'status':
        gd.currentStatus = {
          ready: result.data.ready,
          leadOff: result.data.leadOff,
          isRest: result.data.isRest,
          baselineSDNN: result.data.baselineSDNN,
        };
        console.log('[DATA] 状态 | 就绪:', result.data.ready,
          '| 电极:', result.data.leadOff ? '脱落⚠️' : '正常✅',
          '|', result.data.isRest ? '🧘静息' : '🏃运动',
          '| 基线SDNN:', result.data.baselineSDNN.toFixed(1));
        dataLogger.record('status', result.data);
        break;

      case 'fusion':
        gd.currentFusion = {
          finalAlertLevel: result.data.finalAlertLevel,
          state: result.data.state,
          aiAlertLevel: result.data.aiAlertLevel,
          aiCode: result.data.aiCode,
          hrvAlertLevel: result.data.hrvAlertLevel,
          hrvCode: result.data.hrvCode,
          recCode: result.data.recCode,
        };
        console.log('[DATA] 融合 | 最终警报:', C.ALERT_LEVEL_TEXT[result.data.finalAlertLevel],
          '| 状态:', result.data.state,
          '| AI码:', result.data.aiCode, '(' + (C.AI_RESULT_TEXT[result.data.aiCode] || '?') + ')',
          '| HRV码:', result.data.hrvCode, '(' + (C.HRV_RESULT_TEXT[result.data.hrvCode] || '?') + ')',
          '| 建议:', C.RECOMMENDATION_TEXT[result.data.recCode] || '?');
        dataLogger.record('fusion', result.data);
        break;
    }
  },

  // ╔══════════════════════════════════════════════╗
  // ║  波形缓冲区                                  ║
  // ╚══════════════════════════════════════════════╝

  appendWavePoints(points) {
    const gd = this.globalData;
    gd.wavePoints = gd.wavePoints.concat(points);

    // 保留最近 1000 点 (10秒 @100Hz)
    const MAX = 1000;
    if (gd.wavePoints.length > MAX) {
      gd.wavePoints = gd.wavePoints.slice(gd.wavePoints.length - MAX);
    }
  },
});
