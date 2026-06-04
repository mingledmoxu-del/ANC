#!/usr/bin/env python3
"""
解析 secPath 输出的系数, 转为 C++ std::array 定义, 可直接粘贴到 constants.h

用法:
    sudo ./secPath | python3 Scripts/coeffs_to_cpp_array.py > coeffs_output.txt
    # 查看 coeffs_output.txt, 将内容复制到 constants.h 的 FX_FILTER_COEFFS

注意: secPath 输出格式为每行一个浮点数加逗号:
    0.001234,
    -0.005678,
    ...
"""

import sys
import re

def main():
    coeffs = []
    for line in sys.stdin:
        line = line.strip()
        # 跳过非数字行
        if not line or line.startswith("Final") or line.startswith("["):
            continue
        # 尝试提取浮点数
        match = re.match(r'^([-+]?\d+\.?\d*(?:[eE][-+]?\d+)?),?\s*$', line)
        if match:
            val = float(match.group(1))
            coeffs.append(val)

    if not coeffs:
        print("// 未解析到系数! 检查 secPath 输出格式", file=sys.stderr)
        sys.exit(1)

    n = len(coeffs)
    print(f"// 自动生成: {n} tap 次级路径脉冲响应")
    print(f"// 测量时间: see secPath output header")
    print(f"const std::array<sample_type, {n}> FX_FILTER_COEFFS = {{")
    for i in range(0, n, 6):
        chunk = coeffs[i:i+6]
        line = "    " + ", ".join(f"{v:.10f}" for v in chunk)
        if i + 6 < n:
            line += ","
        print(line)
    print("};")
    print()
    print(f"// 若改变 N 也更新 FX_FILTER_LENGTH = {n}")

if __name__ == "__main__":
    main()
