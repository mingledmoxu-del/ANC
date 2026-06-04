#!/usr/bin/env python3
"""
ANC 结果频谱分析工具
分析 rec/*.dat 文件, 打印衰减 dB + 频谱图

用法:
    # 分析单频测试
    python3 Scripts/analyze_anc_results.py rec/sine_anc_err_mic.dat --freq 200

    # 分析混合 ANC 测试 (宽带)
    python3 Scripts/analyze_anc_results.py rec/hybrid_anc_err_mic.dat

    # 对比 ANC 开关
    python3 Scripts/analyze_anc_results.py rec/before.dat rec/after.dat
"""

import sys
import struct
import numpy as np
import matplotlib.pyplot as plt
from argparse import ArgumentParser

SAMPLE_RATE = 48000  # 与 constants.h 一致


def load_fixed32_dat(path):
    """载入 fixed_sample_type(32-bit signed int) 的 .dat 文件"""
    raw = np.fromfile(path, dtype=np.int32)
    # 转 float (-1.0 ~ 1.0)
    data = raw.astype(np.float64) / np.iinfo(np.int32).max
    return data


def compute_psd(data, fs=SAMPLE_RATE, nperseg=4096):
    """计算功率谱密度"""
    from scipy import signal
    f, psd = signal.welch(data, fs=fs, nperseg=nperseg, noverlap=nperseg//2)
    psd_db = 10 * np.log10(psd + 1e-20)
    return f, psd_db


def analyze_single_file(path, target_freq=None):
    """分析单个文件: RMS + 频谱"""
    data = load_fixed32_dat(path)
    rms = 20 * np.log10(np.std(data) + 1e-10)

    print(f"文件: {path}")
    print(f"  样本数: {len(data)} ({len(data)/SAMPLE_RATE:.1f} s)")
    print(f"  RMS: {rms:.1f} dBFS")

    f, psd_db = compute_psd(data)

    if target_freq:
        # 找目标频率 ±50 Hz 内的能量
        mask = (f >= target_freq - 50) & (f <= target_freq + 50)
        peak_idx = np.argmax(psd_db[mask])
        peak_freq = f[mask][peak_idx]
        peak_db = psd_db[mask][peak_idx]
        print(f"  目标 {target_freq} Hz 峰: {peak_db:.1f} dB @ {peak_freq:.1f} Hz")

    return data, f, psd_db


def main():
    parser = ArgumentParser(description="ANC 结果频谱分析")
    parser.add_argument("files", nargs="+", help=".dat 文件路径")
    parser.add_argument("--freq", type=float, default=None,
                        help="目标频率 (单频测试)")
    parser.add_argument("--plot", action="store_true",
                        help="显示频谱图")
    args = parser.parse_args()

    results = []
    for path in args.files:
        data, f, psd_db = analyze_single_file(path, args.freq)
        results.append((path, data, f, psd_db))

    # 对比多文件
    if len(results) >= 2:
        print("\n========== 对比 ==========")
        for i in range(1, len(results)):
            before_rms = 20 * np.log10(np.std(results[0][1]) + 1e-10)
            after_rms  = 20 * np.log10(np.std(results[i][1]) + 1e-10)
            print(f"  {results[0][0]} vs {results[i][0]}:")
            print(f"    RMS: {before_rms:.1f} → {after_rms:.1f} dBFS")
            print(f"    衰减: {before_rms - after_rms:.1f} dB")

    if args.plot and len(results) >= 1:
        plt.figure(figsize=(10, 6))
        for path, data, f, psd_db in results:
            label = path.split("/")[-1]
            plt.semilogx(f, psd_db, label=label)
        plt.grid(True, alpha=0.3)
        plt.xlabel("Frequency (Hz)")
        plt.ylabel("PSD (dB)")
        plt.title("ANC 频谱对比")
        plt.legend()
        if args.freq:
            plt.axvline(args.freq, color="r", linestyle="--", alpha=0.5)
        plt.xlim(20, SAMPLE_RATE/2)
        plt.tight_layout()
        plt.show()

    # 判断通过
    if len(results) >= 2:
        attenuation = (20 * np.log10(np.std(results[0][1]) + 1e-10) -
                       20 * np.log10(np.std(results[1][1]) + 1e-10))
        if attenuation >= 10:
            print("\n✓ 通过: ≥ 10 dB 衰减")
        elif attenuation >= 3:
            print(f"\n⚠ 部分降噪: {attenuation:.1f} dB")
        else:
            print(f"\n✗ 未收敛: {attenuation:.1f} dB")


if __name__ == "__main__":
    main()
