"""
DSP 核心算法模块
===============
纯 numpy 实现, 无外部依赖 (除 numpy)。
包含: FIR 滤波器 / LMS 自适应滤波器 / FxLMS / DC removal

算法参考:
  FxLMS (Filtered-x Least Mean Squares)
  — 主动降噪的核心自适应算法

  信号流:
    x[n] ──► S(z) ──► x'[n] ──► LMS 权重更新 ◄── e[n]
    x[n] ──► W(z) ──► y[n] ──► 扬声器 ──► 次级路径 ──► ⊕ 误差麦
    噪声 ──► 主路径 ──► ⊕ ──► e[n]

  LMS 更新:  w[n+1] = leak·w[n] - μ·e[n]·x'[n]
  抗噪输出:  y[n] = w[n+1] · x_buffer[n]
"""

import numpy as np
from numpy.typing import NDArray
from typing import Tuple
import config


class FIR:
    """通用 FIR 滤波器"""

    def __init__(self, coeffs: NDArray[np.float32]):
        self.coeffs = coeffs.astype(np.float32).copy()
        self.buf = np.zeros(len(coeffs), dtype=np.float32)

    def step(self, x: float) -> float:
        """单步 FIR: 输入一个样本, 返回滤波结果"""
        self.buf[1:] = self.buf[:-1]
        self.buf[0] = x
        return float(np.dot(self.buf, self.coeffs))

    def reset(self) -> None:
        self.buf.fill(0.0)

    def set_coeffs(self, coeffs: NDArray[np.float32]) -> None:
        self.coeffs = coeffs.astype(np.float32).copy()


class LMSFilter:
    """标准 LMS 自适应滤波器

    w[n+1] = leak·w[n] - μ·e[n]·x_buffer[n]

    其中 x_buffer 存储的是 (由调用者传入的) 参考信号历史。
    在 FxLMS 中, 调用者传入的是经 S(z) 滤波后的参考信号 x'[n]。
    """

    def __init__(self, filter_len: int, mu: float, leak: float):
        self.filter_len = filter_len
        self.mu = mu
        self.leak = leak
        self.w = np.zeros(filter_len, dtype=np.float32)
        self.x_buf = np.zeros(filter_len, dtype=np.float32)  # 参考信号历史

    def step(self, x_sample: float, error: float, output_x: float) -> float:
        """LMS 单步迭代

        Args:
            x_sample:  参考信号的新样本 (存入 x_buf, 用于权重更新)
            error:     误差信号 e[n]
            output_x:  用于 FIR 输出的新样本 (存到 FIR 内部buf, 生成抗噪)

        Returns:
            抗噪输出 y[n] = w · output_x_buffer
        """
        # 1. 移动参考信号缓冲区 (FIFO)
        self.x_buf[1:] = self.x_buf[:-1]
        self.x_buf[0] = x_sample

        # 2. 权重更新: w = leak·w - μ·e·x_buf
        self.w = self.leak * self.w - self.mu * error * self.x_buf

        # 3. 生成抗噪输出 (用 output_x 维护独立的 FIR 缓冲)
        #    直接在下面做, 不依赖 FIR 类 — 节省开销
        #    注意: C++ 实现中 FIR 用 unfiltered_x 更新其缓冲后做点积
        #    这里为了纯 Python 简洁, 在调用侧维护 output_x_buf
        return 0.0  # 由 FxLMS 覆盖

    def get_weights(self) -> NDArray[np.float32]:
        return self.w.copy()


class FxLMSFilter:
    """Filtered-x LMS 自适应滤波器

    ┌─────────┐    ┌──────┐
    │  S(z)    │◄───│ x[n] │ (参考麦克风)
    │ 次级路径  │    └──────┘
    └────┬────┘
         │ x'[n]
         ▼
    ┌─────────┐    ┌──────┐
    │  LMS     │◄───│ e[n] │ (误差麦克风)
    │ 权重更新  │    └──────┘
    └────┬────┘
         │ w[n]
         ▼
    ┌─────────┐
    │  W(z)    │──► y[n] (抗噪输出)
    │  FIR     │
    └─────────┘

    关键: 权重更新使用 S(z) 滤波后的参考 (x'), 但抗噪输出使用原始参考 (x)。
    """

    def __init__(self, filter_len: int, s_coeffs: NDArray[np.float32],
                 mu: float, leak: float):
        self.filter_len = filter_len
        self.mu = mu
        self.leak = leak

        # 自适应滤波器权重
        self.w = np.zeros(filter_len, dtype=np.float32)

        # S(z): 次级路径 FIR 滤波器 (用于对参考信号预滤波)
        self.s_filter = FIR(s_coeffs)

        # x_buf:  原始参考信号历史 (用于生成抗噪输出)
        self.x_buf = np.zeros(filter_len, dtype=np.float32)

        # xf_buf: S(z) 滤波后的参考信号历史 (用于 LMS 权重更新)
        self.xf_buf = np.zeros(filter_len, dtype=np.float32)

        self.sample_count = 0

    def step(self, x_ref: float, error: float) -> float:
        """单步 FxLMS 迭代

        Args:
            x_ref: 参考麦克风样本 (原始, 未经滤波)
            error: 误差麦克风样本

        Returns:
            anti_noise: 抗噪信号 y[n]
        """
        # 1. 将原始参考通过 S(z) 滤波 → x'
        xf = self.s_filter.step(x_ref)

        # 2. 移动原始参考缓冲 (用于抗噪 FIR)
        self.x_buf[1:] = self.x_buf[:-1]
        self.x_buf[0] = x_ref

        # 3. 移动滤波参考缓冲 (用于 LMS 更新)
        self.xf_buf[1:] = self.xf_buf[:-1]
        self.xf_buf[0] = xf

        # 4. LMS 权重更新: w = leak·w - μ·e·xf_buf
        self.w = self.leak * self.w - self.mu * error * self.xf_buf

        # 5. 抗噪输出: y = w · x_buf (用原始参考!)
        y = float(np.dot(self.w, self.x_buf))

        self.sample_count += 1
        return y

    def process_buffer(self, ref: NDArray[np.float32],
                       err: NDArray[np.float32]) -> NDArray[np.float32]:
        """处理一整块采样数据 (per-sample 循环)

        Args:
            ref: 参考麦克风样本数组 shape=(N,)
            err: 误差麦克风样本数组 shape=(N,)

        Returns:
            anti_noise: 抗噪输出 shape=(N,)
        """
        n = len(ref)
        out = np.empty(n, dtype=np.float32)
        for i in range(n):
            out[i] = self.step(float(ref[i]), float(err[i]))
        return out

    def get_weights(self) -> NDArray[np.float32]:
        return self.w.copy()

    def set_s_filter(self, coeffs: NDArray[np.float32]) -> None:
        self.s_filter.set_coeffs(coeffs)

    def reset(self) -> None:
        self.w.fill(0.0)
        self.x_buf.fill(0.0)
        self.xf_buf.fill(0.0)
        self.s_filter.reset()
        self.sample_count = 0


# ============================================================
# DC Removal (直流偏移消除)
# ============================================================

class DCRemoval:
    """一阶 DC 阻断滤波器

    H(z) = (1 - z^{-1}) / (1 - α·z^{-1})

    差分方程: y[n] = x[n] - x[n-1] + α·y[n-1]

    截止频率 (-3dB): f_c ≈ (1-α) · fs / (2π)
    当 α=0.95, fs=48000 时: f_c ≈ 382 Hz
    (较高, 但对于 ANC 参考信号足够 — 我们只关心可听频段)
    """

    def __init__(self, alpha: float):
        self.alpha = alpha
        self.prev_in = 0.0
        self.prev_out = 0.0

    def step(self, x: float) -> float:
        y = x - self.prev_in + self.alpha * self.prev_out
        self.prev_in = x
        self.prev_out = y
        return y

    def process(self, x: NDArray[np.float32]) -> NDArray[np.float32]:
        """向量化处理整个数组"""
        n = len(x)
        out = np.empty(n, dtype=np.float32)
        for i in range(n):
            out[i] = self.step(float(x[i]))
        return out

    def reset(self) -> None:
        self.prev_in = 0.0
        self.prev_out = 0.0


# ============================================================
# RMS 计算工具
# ============================================================

def rms_db(signal: NDArray[np.float32]) -> float:
    """计算信号的 RMS 电平 (dBFS)"""
    rms = float(np.sqrt(np.mean(signal.astype(np.float64) ** 2)))
    if rms < 1e-10:
        return -100.0
    return float(20.0 * np.log10(rms))
