// ╔══════════════════════════════════════════════╗
// ║  波形缓冲区管理                              ║
// ╚══════════════════════════════════════════════╝
//
// 维护一个环形缓冲区，存储最近 3000 个采样点（100Hz × 30秒）。
// 通过 getApp().globalData.wavePoints 访问。

const MAX_POINTS = 3000;

/**
 * 追加采样点到波形缓冲区
 * @param {number[]} points - 新增的采样点数组
 * @param {number[]} wavePoints - 当前波形数组（来自 globalData.wavePoints）
 * @returns {number[]} 更新后的波形数组
 */
function appendPoints(points, wavePoints) {
  const result = wavePoints.concat(points);
  if (result.length > MAX_POINTS) {
    return result.slice(result.length - MAX_POINTS);
  }
  return result;
}

/**
 * 计算波形的显示范围
 * @param {number[]} points - 采样点数组
 * @returns {{ min: number, max: number, range: number }}
 */
function getRange(points) {
  if (points.length === 0) {
    return { min: -2048, max: 2048, range: 4096 };
  }

  let min = Infinity;
  let max = -Infinity;

  for (let i = 0; i < points.length; i++) {
    const v = points[i];
    if (isNaN(v)) continue;
    if (v < min) min = v;
    if (v > max) max = v;
  }

  if (min === Infinity) {
    return { min: -2048, max: 2048, range: 4096 };
  }

  // 扩展 10% 边距
  const margin = (max - min) * 0.1 || 100;
  return {
    min: min - margin,
    max: max + margin,
    range: max - min + margin * 2,
  };
}

/**
 * 清空波形缓冲区
 */
function clear() {
  return [];
}

module.exports = {
  appendPoints,
  getRange,
  clear,
  MAX_POINTS,
};
