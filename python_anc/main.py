#!/usr/bin/env python3
"""
Python FxLMS 主动降噪系统 — CLI 统一入口
=========================================

子命令:
  run         实时 ANC 降噪
  measure     次级路径 S(z) 离线建模
  record      录制参考麦 + 误差麦 (用于离线分析)
  devices     列出音频设备

示例:
  python main.py run                     # 启动实时 ANC (Ctrl+C 停止)
  python main.py run --duration 30       # 运行 30 秒
  python main.py run --no-anc            # 仅环回 (ANC 关闭, 测 baseline)

  python main.py measure                 # 测 S(z), 输出系数
  python main.py measure --duration 5 -o my_s.npy

  python main.py record --duration 10    # 录制 10 秒到 rec/ 目录
  python main.py devices                 # 查看音频设备列表

安装依赖:
  pip install -r requirements.txt
"""

import sys
import os
import argparse
import time
import numpy as np

try:
    import sounddevice as sd
except ImportError:
    print("请安装依赖: pip install -r requirements.txt")
    sys.exit(1)


# ============================================================
# 子命令: run — 实时 ANC
# ============================================================
def cmd_run(args):
    from audio_engine import ANCEngine

    # 可选: 加载 S(z) 系数
    if args.s_filter:
        import config
        config.S_FILTER_COEFFS = np.load(args.s_filter).astype(np.float32)
        print(f"[config] 加载 S(z) 系数: {args.s_filter} ({len(config.S_FILTER_COEFFS)} taps)")

    engine = ANCEngine()

    if args.no_anc:
        engine.anc_enabled = False
        print("[config] ANC 已禁用 (环回模式)")

    if args.reset_interval:
        # 周期性重置滤波器 (用于测量收敛速度)
        print(f"[config] 滤波器每 {args.reset_interval}s 自动重置")

    engine.start(duration_sec=args.duration)


# ============================================================
# 子命令: measure — 次级路径建模
# ============================================================
def cmd_measure(args):
    from sec_path import run_sec_path_modeling

    coeffs = run_sec_path_modeling(
        duration_sec=args.duration,
        probe_volume=args.volume,
        output_file=args.output,
    )

    # 提示如何集成到 config
    print("\n  ── 下一步 ──")
    print("  将上述系数复制到 python_anc/config.py:")
    print("    S_FILTER_COEFFS = np.load('s_filter_coeffs.npy')")
    print("  或运行时加载:")
    print(f"    python main.py run --s-filter {args.output or 's_filter_coeffs.npy'}")


# ============================================================
# 子命令: record — 录制噪声数据
# ============================================================
def cmd_record(args):
    from audio_engine import ANCEngine

    # 创建输出目录
    os.makedirs("rec", exist_ok=True)

    print("═" * 55)
    print("  录制参考麦 + 误差麦数据")
    print("═" * 55)
    print(f"  时长:     {args.duration} 秒")
    print(f"  采样率:   {args.sample_rate} Hz")
    print(f"  声道:     {args.channels}")
    print(f"  输出目录: rec/")
    print("─" * 55)

    inp_idx = args.input_device
    out_idx = args.output_device

    # 收集数据
    total_frames = int(args.duration * args.sample_rate)
    data = np.empty((total_frames, args.channels), dtype=np.float32)
    frame_idx = [0]  # mutable counter in closure

    def callback(indata, outdata, frames, time_info, status):
        if status:
            print(f"  [!] {status}", flush=True)
        n = min(frames, total_frames - frame_idx[0])
        if n > 0:
            data[frame_idx[0]:frame_idx[0] + n] = indata[:n]
            frame_idx[0] += n
        outdata.fill(0.0)  # 静音输出

    stream = sd.Stream(
        samplerate=args.sample_rate,
        blocksize=args.block_size,
        device=(inp_idx, out_idx),
        channels=(args.channels, args.channels),
        dtype='float32',
        callback=callback,
        latency='low',
    )

    t_start = time.monotonic()
    with stream:
        while frame_idx[0] < total_frames:
            time.sleep(0.05)

    t_total = time.monotonic() - t_start

    # 保存
    np.save("rec/ref_mic.npy", data[:, 0])
    np.save("rec/err_mic.npy", data[:, 1])
    # 也存一个合并的
    np.save("rec/stereo.npy", data)

    print(f"\n  完成! 耗时 {t_total:.1f}s, 录制 {frame_idx[0]} 帧")
    print(f"  文件:")
    print(f"    rec/ref_mic.npy  — 参考麦克风 ({data[:, 0].nbytes/1024:.0f} KB)")
    print(f"    rec/err_mic.npy  — 误差麦克风 ({data[:, 1].nbytes/1024:.0f} KB)")
    print(f"    rec/stereo.npy   — 立体声 ({data.nbytes/1024:.0f} KB)")
    print("═" * 55)


# ============================================================
# 子命令: devices
# ============================================================
def cmd_devices(args):
    from audio_engine import ANCEngine
    ANCEngine.list_devices()


# ============================================================
# 主入口
# ============================================================
def main():
    parser = argparse.ArgumentParser(
        description="Python FxLMS 主动降噪系统",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command", help="子命令")

    # ---- run ----
    p_run = sub.add_parser("run", help="启动实时 ANC 降噪")
    p_run.add_argument("--duration", "-d", type=float, default=None,
                       help="运行时长 (秒), 默认无限 (Ctrl+C 停止)")
    p_run.add_argument("--no-anc", action="store_true",
                       help="禁用 ANC (环回模式, 用于测量 baseline)")
    p_run.add_argument("--reset-interval", "-r", type=float, default=None,
                       help="每隔 N 秒自动重置滤波器")
    p_run.add_argument("--s-filter", "-s", type=str, default=None,
                       help="加载 S(z) 滤波器系数 (.npy 文件)")

    # ---- measure ----
    p_meas = sub.add_parser("measure", help="次级路径 S(z) 离线建模")
    p_meas.add_argument("--duration", "-d", type=float, default=3.0,
                        help="建模时长 (秒), 默认 3")
    p_meas.add_argument("--volume", "-v", type=float, default=0.03,
                        help="探测白噪声音量 (0~1), 默认 0.03")
    p_meas.add_argument("--output", "-o", type=str, default=None,
                        help="系数保存路径 (.npy), 默认 s_filter_coeffs.npy")

    # ---- record ----
    p_rec = sub.add_parser("record", help="录制噪声数据")
    p_rec.add_argument("--duration", "-d", type=float, default=10.0,
                       help="录制时长 (秒), 默认 10")
    p_rec.add_argument("--sample-rate", "-r", type=int, default=48000,
                       help="采样率, 默认 48000")
    p_rec.add_argument("--channels", "-c", type=int, default=2,
                       help="声道数, 默认 2")
    p_rec.add_argument("--block-size", "-b", type=int, default=256,
                       help="块大小, 默认 256")
    p_rec.add_argument("--input-device", "-i", type=int, default=None,
                       help="输入设备索引")
    p_rec.add_argument("--output-device", "-o", type=int, default=None,
                       help="输出设备索引")

    # ---- devices ----
    sub.add_parser("devices", help="列出音频设备")

    args = parser.parse_args()

    if args.command == "run":
        cmd_run(args)
    elif args.command == "measure":
        cmd_measure(args)
    elif args.command == "record":
        cmd_record(args)
    elif args.command == "devices":
        cmd_devices(args)
    else:
        parser.print_help()
        print("\n示例:")
        print("  python main.py run              # 启动实时 ANC")
        print("  python main.py measure          # 测次级路径 S(z)")
        print("  python main.py record -d 10     # 录制 10 秒数据")
        print("  python main.py devices          # 列出音频设备")


if __name__ == "__main__":
    main()
