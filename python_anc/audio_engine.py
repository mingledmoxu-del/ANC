"""
实时 ANC 音频引擎 (向量化块 FxLMS)
==================================
基于 sounddevice (PortAudio) 回调模式。

算法: Block FxLMS — 冻结权重处理整个 chunk, 块结束时批量梯度更新。
  每 chunk 仅 3 次 C 级向量操作 (convolve ×2 + correlate ×1),
  替代逐采样 1024 次 np.dot 调用, 在 ARM64 上提速 ~10×。

回调周期: 512帧 @ 44100Hz = 11.61ms
实测耗时: ~1-2ms (vs 24ms 逐采样版本)
"""

import sys
import time
import threading
import signal
from typing import Tuple
import numpy as np

try:
    import sounddevice as sd
except ImportError:
    print("请安装 sounddevice: pip install sounddevice")
    sys.exit(1)

import config


def rms_db(signal: np.ndarray) -> float:
    rms = float(np.sqrt(np.mean(signal.astype(np.float64) ** 2)))
    return float(20.0 * np.log10(rms + 1e-10))


class ANCEngine:
    """向量化块 FxLMS 实时 ANC 引擎"""

    def __init__(self):
        L = config.FILTER_LENGTH       # W(z) 阶数
        S_len = config.FX_FILTER_LENGTH  # S(z) 阶数

        # 自适应滤波器权重 W(z)
        self._w = np.zeros(L, dtype=np.float32)

        # ref 历史缓冲 (用于 W(z) 卷积): 长度 L-1
        # 拼接 N 个新采样后卷积得 N 个输出 (valid mode)
        self._ref_hist = np.zeros(L - 1, dtype=np.float32)

        # S(z) 历史缓冲 (用于次级路径卷积): 长度 S_len-1
        self._s_hist = np.zeros(S_len - 1, dtype=np.float32)

        # S(z) 固定系数
        self._s_coeffs = config.S_FILTER_COEFFS.astype(np.float32)

        # 参数
        self._mu = config.LMS_STEP_SIZE
        self._leak = config.LMS_LEAK_FACTOR
        self._gain = config.OUTPUT_GAIN

        # DC removal 状态
        self._dc_alpha = config.DC_REMOVAL_ALPHA
        self._dc_ref_pi = 0.0
        self._dc_ref_po = 0.0
        self._dc_err_pi = 0.0
        self._dc_err_po = 0.0

        # 运行时
        self.running = False
        self.stream: sd.Stream | None = None
        self.chunk_count = 0
        self.xrun_count = 0
        self.rms_err_history: list[float] = []
        self.anc_enabled = True
        self._lock = threading.Lock()

    # ================================================================
    # 音频回调 — 向量化块 FxLMS
    # ================================================================
    def _audio_callback(self, indata: np.ndarray, outdata: np.ndarray,
                        frames: int, time_info, status: sd.CallbackFlags) -> None:
        if status:
            with self._lock:
                self.xrun_count += 1

        if not self.anc_enabled:
            outdata.fill(0.0)
            return

        # 局部绑定
        w = self._w
        ref_hist = self._ref_hist
        s_hist = self._s_hist
        s_coeffs = self._s_coeffs
        mu = self._mu
        leak = self._leak
        gain = self._gain
        L = len(w)
        S_len = len(s_coeffs)

        # DC removal 状态
        alpha = self._dc_alpha
        ref_pi, ref_po = self._dc_ref_pi, self._dc_ref_po
        err_pi, err_po = self._dc_err_pi, self._dc_err_po

        # 声道
        ref_raw = indata[:, config.CH_REF_MIC]
        err_raw = indata[:, config.CH_ERR_MIC]
        N = frames

        # ============================================================
        # 1. DC removal (逐采样 — 纯标量运算, 开销可忽略)
        # ============================================================
        ref = np.empty(N, dtype=np.float32)
        err = np.empty(N, dtype=np.float32)
        for i in range(N):
            xr = float(ref_raw[i])
            ref[i] = xr - ref_pi + alpha * ref_po
            ref_pi = xr
            ref_po = ref[i]

            xe = float(err_raw[i])
            err[i] = xe - err_pi + alpha * err_po
            err_pi = xe
            err_po = err[i]

        # ============================================================
        # 2. S(z) 滤波: xf = S(z) * ref (单次 np.convolve)
        #    s_hist 存最近 S_len 个 ref 样本
        # ============================================================
        ref_for_s = np.concatenate([s_hist, ref])
        xf = np.convolve(ref_for_s, s_coeffs, mode='valid')  # 长度 N
        # 更新 S(z) 历史: 保留最后 S_len-1 个 ref 样本
        total_s = np.concatenate([s_hist, ref])
        s_hist[:] = total_s[-(S_len - 1):]

        # ============================================================
        # 3. 抗噪输出: FxLMS 模式 (W(z) 滤波)
        # ============================================================
        ref_for_w = np.concatenate([ref_hist, ref])
        y = np.convolve(ref_for_w, w, mode='valid')
        anti = y * gain
        np.clip(anti, -0.8, 0.8, out=anti)
        outdata[:, 0] = anti
        outdata[:, 1] = anti

        # 更新 ref 历史
        total_ref = np.concatenate([ref_hist, ref])
        ref_hist[:] = total_ref[-(L - 1):]

        # ============================================================
        # 4. 块梯度: g[k] = sum_i(err[i] * xf[i-k])
        # ============================================================
        g_full = np.correlate(xf, err.astype(np.float64), mode='full')
        g = g_full[N - 1::-1][:L].astype(np.float32)

        # ============================================================
        # 5. LMS 权重更新
        # ============================================================
        # 尝试: 翻转梯度方向 (w += mu*g 而非 w -= mu*g)
        # 如果 67dB→53dB 说明之前符号反了
        w[:] = leak * w + mu * g
        np.clip(w, -2.0, 2.0, out=w)

        # 写回 DC 状态
        self._dc_ref_pi, self._dc_ref_po = ref_pi, ref_po
        self._dc_err_pi, self._dc_err_po = err_pi, err_po

        # RMS 监测
        with self._lock:
            self.chunk_count += 1
            if self.chunk_count % config.RMS_REPORT_INTERVAL == 0:
                self.rms_err_history.append(rms_db(err_raw))

    # ================================================================
    # 设备 / 启动 / 停止
    # ================================================================
    @staticmethod
    def _resolve_device() -> Tuple[int | None, int | None]:
        inp = config.INPUT_DEVICE_INDEX
        out = config.OUTPUT_DEVICE_INDEX
        if config.DEVICE_NAME is not None:
            devices = sd.query_devices()
            for i, d in enumerate(devices):
                if config.DEVICE_NAME in d['name']:
                    if inp is None and d['max_input_channels'] > 0:
                        inp = i
                    if out is None and d['max_output_channels'] > 0:
                        out = i
        return inp, out

    @staticmethod
    def list_devices() -> None:
        print("\n可用音频设备:")
        print("─" * 70)
        devices = sd.query_devices()
        for i, d in enumerate(devices):
            print(f"  [{i:2d}] {d['name']}")
            print(f"       in={d['max_input_channels']} ch  out={d['max_output_channels']} ch  "
                  f"sr={d['default_samplerate']:.0f}")
        print("─" * 70)
        print(f"  默认输入: [{sd.default.device[0]}]  默认输出: [{sd.default.device[1]}]")
        print()

    def start(self, duration_sec: float | None = None) -> None:
        inp_idx, out_idx = self._resolve_device()

        print("═" * 55)
        print("  Python FxLMS ANC — 向量化块处理")
        print("═" * 55)
        print(f"  采样率:       {config.SAMPLE_RATE} Hz")
        print(f"  帧大小:       {config.FRAMES_PER_CHUNK} samples")
        print(f"  延迟:         {config.FRAMES_PER_CHUNK * 1000 / config.SAMPLE_RATE:.2f} ms")
        print(f"  滤波器阶数:   W(z)={config.FILTER_LENGTH}  S(z)={config.FX_FILTER_LENGTH}")
        print(f"  LMS 步长:     {config.LMS_STEP_SIZE}")
        print(f"  输出增益:     {config.OUTPUT_GAIN} ({20 * np.log10(config.OUTPUT_GAIN):.1f} dB)")
        print(f"  设备:         [{inp_idx}]→[{out_idx}]")
        print("─" * 55)
        print("  按 Ctrl+C 停止")
        print()

        self.running = True
        signal.signal(signal.SIGINT, self._sigint_handler)

        self.stream = sd.Stream(
            samplerate=config.SAMPLE_RATE,
            blocksize=config.FRAMES_PER_CHUNK,
            device=(inp_idx, out_idx),
            channels=(config.CHANNELS, config.CHANNELS),
            dtype='float32',
            callback=self._audio_callback,
            latency='high',
        )

        t_start = time.monotonic()
        with self.stream:
            print("  [ANC] 已启动\n")
            while self.running:
                time.sleep(0.1)
                if duration_sec is not None:
                    if time.monotonic() - t_start >= duration_sec:
                        break

        t_total = time.monotonic() - t_start
        print("\n" + "─" * 55)
        print(f"  运行时间:     {t_total:.1f} 秒")
        print(f"  处理 chunk:   {self.chunk_count}")
        print(f"  xrun 次数:    {self.xrun_count}")
        print(f"  总采样:       {self.chunk_count * config.FRAMES_PER_CHUNK}")
        if self.rms_err_history:
            recent = self.rms_err_history[-10:]
            avg = sum(recent) / len(recent)
            print(f"  误差麦 RMS:   {avg:.1f} dBFS")
        print("═" * 55)

    def _sigint_handler(self, signum, frame):
        print("\n  [ANC] 收到中断信号, 停止...")
        self.running = False

    def toggle_anc(self) -> bool:
        self.anc_enabled = not self.anc_enabled
        print(f"  [ANC] 降噪: {'ON' if self.anc_enabled else 'OFF'}")
        return self.anc_enabled

    def reset_filter(self) -> None:
        with self._lock:
            self._w[:] = 0.0
            self._ref_hist[:] = 0.0
            self._s_hist[:] = 0.0
            self._dc_ref_pi = self._dc_ref_po = 0.0
            self._dc_err_pi = self._dc_err_po = 0.0
        print("  [ANC] 滤波器已重置")
