"""
次级路径 S(z) 离线建模
=======================
播放白噪声探测信号, 用 LMS 算法辨识扬声器 → 误差麦克风
之间的声学传递函数 (脉冲响应)。

原理:
  播放白噪声 probe[n] → 扬声器 → 声学路径 S(z) → 误差麦捕获 err[n]
  LMS 权重更新: ŝ -= μ · err[n] · probe_buf[n]
  (与 FxLMS 内部的 LMS 更新使用相同符号约定, 系数可直接复用)

  收敛后 Ŝ(z) ∝ S(z), 输出 FIR 系数供 FxLMS 的 S(z) 滤波器使用。

用法:
  python sec_path.py                    # 使用默认参数
  python sec_path.py --duration 5       # 5 秒建模
  python sec_path.py --volume 0.05      # 探测音量 5%
  python sec_path.py --output my_s.npy  # 保存到文件
"""

import sys
import time
import argparse
import numpy as np

try:
    import sounddevice as sd
except ImportError:
    print("请安装 sounddevice: pip install sounddevice")
    sys.exit(1)

from dsp import FIR, DCRemoval
import config


class SecPathModeler:
    """次级路径离线建模器"""

    def __init__(self, filter_len: int = config.FX_FILTER_LENGTH,
                 mu: float = config.SEC_PATH_MU,
                 probe_volume: float = config.SEC_PATH_PROBE_VOLUME):
        self.filter_len = filter_len
        self.mu = mu
        self.probe_volume = probe_volume

        # LMS 辨识滤波器: 权重 ŝ 将收敛到 S(z)
        self.s_hat = np.zeros(filter_len, dtype=np.float32)
        self.probe_buf = np.zeros(filter_len, dtype=np.float32)

        # DC removal
        self.dc = DCRemoval(config.DC_REMOVAL_ALPHA)

        # 统计
        self.sample_count = 0
        self.running = False

    def step(self, probe: float, err_mic: float) -> float:
        """LMS 系统辨识单步

        符号约定与 dsp.FxLMSFilter 一致:
          ŝ -= μ · err_mic · probe_buf
        离线辨识得到的系数可直接载入 FxLMS 的 S(z) 滤波器。

        Args:
            probe:   探测白噪声信号 (扬声器播放值)
            err_mic: 误差麦克风捕获值

        Returns:
            y_hat: LMS 滤波器预测值
        """
        # 移动探测信号缓冲
        self.probe_buf[1:] = self.probe_buf[:-1]
        self.probe_buf[0] = probe

        # 滤波器预测: ŷ = ŝ · probe_buf
        y_hat = float(np.dot(self.s_hat, self.probe_buf))

        # LMS 权重更新: ŝ -= μ · err_mic · probe_buf
        # (与 FxLMS 的 w -= μ·err·xf_buf 符号一致)
        self.s_hat -= self.mu * err_mic * self.probe_buf

        self.sample_count += 1
        return y_hat

    def get_coefficients(self) -> np.ndarray:
        """返回收敛后的 S(z) 系数"""
        return self.s_hat.copy()


def run_sec_path_modeling(duration_sec: float = config.SEC_PATH_DURATION_SEC,
                          probe_volume: float = config.SEC_PATH_PROBE_VOLUME,
                          output_file: str | None = None) -> np.ndarray:
    """
    运行次级路径离线建模。

    步骤:
      1. 打开音频流 (全双工)
      2. 循环: 生成白噪声 → 播放 → 捕获误差麦 → LMS 辨识
      3. 输出收敛后的 FIR 系数
    """
    modeler = SecPathModeler(
        filter_len=config.FX_FILTER_LENGTH,
        mu=config.SEC_PATH_MU,
        probe_volume=probe_volume,
    )

    # 解析设备
    inp_idx = config.INPUT_DEVICE_INDEX
    out_idx = config.OUTPUT_DEVICE_INDEX

    print("═" * 55)
    print("  次级路径 S(z) 离线建模")
    print("═" * 55)
    print(f"  探测类型:     白噪声 (均匀分布)")
    print(f"  探测音量:     {probe_volume * 100:.1f}%")
    print(f"  建模时长:     {duration_sec:.1f} 秒")
    print(f"  滤波器阶数:   {config.FX_FILTER_LENGTH}")
    print(f"  LMS 步长:     {config.SEC_PATH_MU}")
    print(f"  采样率:       {config.SAMPLE_RATE} Hz")
    print("─" * 55)
    print("  请确保:")
    print("    1. 耳机佩戴妥当")
    print("    2. 环境安静 (避免干扰辨识)")
    print("    3. 音量适度 (默认 3%, 可听见轻嘶声)")
    print("─" * 55)

    # 回调模式: 每个 chunk 内逐采样 LMS
    def callback(indata, outdata, frames, time_info, status):
        if status:
            print(f"  [!] xrun: {status}", flush=True)

        for i in range(frames):
            # 均匀白噪声探测
            probe = float(np.random.uniform(-1.0, 1.0)) * probe_volume

            # 播放到双声道
            outdata[i, 0] = probe
            outdata[i, 1] = probe

            # 捕获误差麦 (右声道) + DC removal
            err_raw = float(indata[i, config.CH_ERR_MIC])
            err = modeler.dc.step(err_raw)

            # LMS 辨识
            modeler.step(probe, err)

    # 流配置: blocksize 设为 0 让 PortAudio 选择
    stream = sd.Stream(
        samplerate=config.SAMPLE_RATE,
        blocksize=config.FRAMES_PER_CHUNK,
        device=(inp_idx, out_idx),
        channels=(config.CHANNELS, config.CHANNELS),
        dtype='float32',
        callback=callback,
        latency='low',
    )

    print("\n  建模中", end="", flush=True)
    t_start = time.monotonic()

    with stream:
        while True:
            elapsed = time.monotonic() - t_start
            if elapsed >= duration_sec:
                break
            # 每秒打印进度
            if int(elapsed) > int(elapsed - 0.1):
                print(".", end="", flush=True)
            time.sleep(0.1)

    t_total = time.monotonic() - t_start
    coeffs = modeler.get_coefficients()

    print(f"\n\n  完成! 耗时 {t_total:.1f} 秒, 处理 {modeler.sample_count} 采样")
    print("─" * 55)
    print(f"\n  S(z) 系数 ({len(coeffs)} 阶 FIR):\n")

    # 打印系数 (Python 数组格式)
    print("  [")
    for i, c in enumerate(coeffs):
        end = "," if i < len(coeffs) - 1 else ""
        print(f"    {c:+.8f}f{end}")
    print("  ]")

    # 统计
    peak_idx = np.argmax(np.abs(coeffs))
    print(f"\n  峰值: coeffs[{peak_idx}] = {coeffs[peak_idx]:+.6f}")
    print(f"  峰值延迟: {peak_idx / config.SAMPLE_RATE * 1000:.2f} ms")
    print("═" * 55)

    # 保存
    if output_file:
        np.save(output_file, coeffs)
        print(f"  系数已保存到: {output_file}")
    else:
        # 默认保存
        default_path = "s_filter_coeffs.npy"
        np.save(default_path, coeffs)
        print(f"  系数已保存到: {default_path}")
        print(f"  使用方法: 在 config.py 中设置:")
        print(f"    import numpy as np")
        print(f"    S_FILTER_COEFFS = np.load('{default_path}')")

    return coeffs


def main():
    parser = argparse.ArgumentParser(
        description="次级路径 S(z) 离线建模")
    parser.add_argument("--duration", "-d", type=float,
                        default=config.SEC_PATH_DURATION_SEC,
                        help=f"建模时长 (秒), 默认 {config.SEC_PATH_DURATION_SEC}")
    parser.add_argument("--volume", "-v", type=float,
                        default=config.SEC_PATH_PROBE_VOLUME,
                        help=f"探测音量 (0~1), 默认 {config.SEC_PATH_PROBE_VOLUME}")
    parser.add_argument("--output", "-o", type=str, default=None,
                        help="系数保存路径 (.npy)")
    parser.add_argument("--list-devices", "-l", action="store_true",
                        help="列出音频设备后退出")
    args = parser.parse_args()

    if args.list_devices:
        print("\n可用音频设备:")
        print("─" * 70)
        devices = sd.query_devices()
        for i, d in enumerate(devices):
            print(f"  [{i:2d}] {d['name']}")
            print(f"       in={d['max_input_channels']}ch  out={d['max_output_channels']}ch  "
                  f"sr={d['default_samplerate']:.0f}")
        print("─" * 70)
        return

    run_sec_path_modeling(
        duration_sec=args.duration,
        probe_volume=args.volume,
        output_file=args.output,
    )


if __name__ == "__main__":
    main()
