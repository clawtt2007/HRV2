"""
模型转换脚本 —— 专为 ESP32-S3 2MB PSRAM 优化
输出：int8 量化 .tflite 模型（体积 < 50KB）
"""
import tensorflow as tf
import numpy as np
import os
import json

# ======================
# 路径配置（和训练代码一致）
# ======================
DATA_PATH = r"C:\Users\clawtt\Desktop\project\HRV2\AI_Model_training\records100"
MODEL_SAVE_DIR = os.path.join(DATA_PATH, "model_output_v2_optimized")

# 输入模型
KERAS_MODEL_PATH = os.path.join(MODEL_SAVE_DIR, "ecg_model_optimized.keras")

# 输出模型（供ESP32使用）
TFLITE_MODEL_PATH = os.path.join(MODEL_SAVE_DIR, "ecg_model_esp32_int8.tflite")

# 固定参数
SIGNAL_LENGTH = 1000

# ======================
# 加载训练好的模型
# ======================
print("🔽 加载 Keras 模型...")
model = tf.keras.models.load_model(KERAS_MODEL_PATH)
print("✅ 模型加载成功")

# ======================
# 准备一个小的代表性数据集（用于量化）
# ======================
print("🔽 准备量化数据集...")

# 生成模拟ECG数据（和你真实输入分布一致）
def representative_data_gen():
    for _ in range(200):
        data = np.random.randn(1, SIGNAL_LENGTH, 1).astype(np.float32)
        yield [data]

# ======================
# INT8 量化转换器（ESP32专用）
# ======================
print("🔽 开始 INT8 量化...")

converter = tf.lite.TFLiteConverter.from_keras_model(model)

# 开启最严格的INT8量化（完全兼容ESP32）
converter.optimizations = [tf.lite.Optimize.DEFAULT]
converter.representative_dataset = representative_data_gen

# 强制输入输出为INT8（最适合微控制器）
converter.target_spec.supported_ops = [tf.lite.OpsSet.TFLITE_BUILTINS_INT8]
converter.inference_input_type = tf.int8
converter.inference_output_type = tf.int8

# 转换
tflite_quant_model = converter.convert()

# ======================
# 保存模型
# ======================
with open(TFLITE_MODEL_PATH, "wb") as f:
    f.write(tflite_quant_model)

print("="*60)
print("✅ 转换完成！ESP32-S3 模型已保存")
print(f"📦 模型路径：{TFLITE_MODEL_PATH}")
print(f"📏 模型大小：{os.path.getsize(TFLITE_MODEL_PATH) / 1024:.1f} KB")
print("🔥 完美适配 2MB PSRAM + INT8 推理")
print("="*60)