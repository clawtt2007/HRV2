# -*- coding: utf-8 -*-
"""
将 tflite 模型转换成 ESP32 可用的 C 头文件数组
"""
import os

# 你的模型路径（自动匹配，不用改）
TFLITE_FILE = "ecg_model_esp32_int8.tflite"
HEADER_FILE = "ecg_model.h"

# 读取二进制模型
with open(TFLITE_FILE, "rb") as f:
    data = f.read()

# 生成 C 语言数组
var_name = "ecg_model_tflite"
c_code = f"""#ifndef ECG_MODEL_H
#define ECG_MODEL_H

#ifdef __has_include
#pragma once
#endif

// 模型数据（存储在 Flash，不占用 RAM）
const unsigned char {var_name}[] = {{
"""

# 每行 12 个数据，格式美化
count = 0
for b in data:
    c_code += f"0x{b:02x}, "
    count += 1
    if count % 12 == 0:
        c_code += "\n    "

c_code += f"""
}};

// 模型长度
const unsigned int {var_name}_len = {len(data)};

#endif // ECG_MODEL_H
"""

# 保存头文件
with open(HEADER_FILE, "w", encoding="utf-8") as f:
    f.write(c_code)

print(f"✅ 转换完成！")
print(f"📄 输入文件：{TFLITE_FILE} ({os.path.getsize(TFLITE_FILE)} 字节)")
print(f"📄 输出文件：{HEADER_FILE}")
print(f"🚀 可直接用于 ESP32 TFLite 推理！")