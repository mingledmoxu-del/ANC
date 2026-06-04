# RPi 4B + WM8960 HAT ANC 开发记录

> 从原始 RPi 3A+ 代码迁移到 RPi 4B + WM8960 HAT 过程中遇到的问题与解决方案

---

## 硬件环境

| 项 | 值 |
|---|-----|
| 主控 | Raspberry Pi 4B |
| 音频 HAT | WM8960 Codec (Waveshare / 同方案) |
| ALSA 设备名 | `plughw:2,0` (card 2: `wm8960-soundcard`) |
| I2C 总线 | `/dev/i2c-1`, WM8960 地址 0x1A |
| MEMS 麦克风 | 板载, 接 WM8960 LINPUT1 / RINPUT1 |
| 输出 | 左右声道扬声器 (耳机插孔) |

---

## 问题列表

### 1. I2C 直接访问失败 — `Device or resource busy`

**现象**: `ioctl(fd, I2C_SLAVE, 0x1A)` 返回 `EBUSY`

**原因**: 内核 ASoC 驱动 `snd-soc-wm8960` 已通过 Device Tree 绑定 WM8960, 占用了 I2C 地址

**解决方案**: 
1. 跳过 I2C 直接访问
2. 改用 ALSA `amixer -c 2 cset numid=N value` 配置 codec
3. 关键寄存器: ALC 关闭 (numid=26), 3D 关闭 (numid=25), 噪声门关闭 (numid=35), 输入增益降低 (numid=8/9 → 1), 耳机音量提升 (numid=11 → 100)

**相关文件**:
- `Sources/wm8960_init.cpp` — `wm8960_configure_alsa()` 函数
- `Headers/wm8960_init.h`

**ALSA 控件速查 (card 2)**:

| 功能 | numid | 推荐值 | 说明 |
|------|-------|--------|------|
| ALC Function | 26 | 0 (Off) | 自动电平干扰 LMS |
| 3D Switch | 25 | off | 立体声增强无用 |
| Noise Gate | 35 | off | 破坏信号连续性 |
| ADC HPF | 19 | off | 我们用软件 DC removal |
| L/R Input Boost | 8, 9 | 1 (13dB) | 防削波 |
| Capture Volume | 1 | 40/63 | 防 ADC 饱和 |
| HP Playback Vol | 11 | 100/127 | 从静音恢复 |
| Output Mixer PCM | 51, 54 | on | DAC→输出路径 |

---

### 2. ALSA PCM 设备找不到 — `No such file or directory`

**现象**: `snd_pcm_open("plughw:0,0")` 失败

**原因**: RPi 4B 音频设备映射:
- Card 0: vc4-hdmi-0 (HDMI 音频)
- Card 1: vc4-hdmi-1 (HDMI 音频)
- **Card 2: wm8960-soundcard** ← WM8960 HAT
- Card 3: bcm2835 Headphones (板载 3.5mm)

**解决方案**: 设备名改为 `plughw:2,0`

**诊断命令**:
```bash
cat /proc/asound/cards
aplay -l
arecord -l
```

**相关文件**:
- `Headers/constants.h` — `RPI_CAPTURE_DEVICE_NAME` / `RPI_PLAYBACK_DEVICE_NAME`

---

### 3. 采样率不匹配 — Capture 48001 vs Playback 48000

**现象**: 链接流 (`snd_pcm_link`) 持续产生 xrun/underrun/overrun (700+ 次/12秒)

**原因**: `init_capture` 和 `init_playback` 各自执行 `*freq = SAMPLE_RATE`, 覆盖了对方协商的采样率。WM8960 实际硬件时钟为 48001 Hz, ALSA `set_rate_near` 返回 48001。但 playback 重新设为 48000, 导致 1 Hz 偏差。

**修复**:
```cpp
// 修复前 (capture.cpp / playback.cpp)
*freq = SAMPLE_RATE;
snd_pcm_hw_params_set_rate_near(handle, params, freq, &dir);

// 修复后
// 不覆盖, 使用调用者传入的值。capture 协商得到 48001 后, playback 传入 48001 得到 48001
snd_pcm_hw_params_set_rate_near(handle, params, freq, &dir);
```

**相关文件**:
- `Sources/capture.cpp` — 删除 `*cap_freq = SAMPLE_RATE`
- `Sources/playback.cpp` — 删除 `*play_freq = SAMPLE_RATE`

---

### 4. OpenMP 多线程导致 xrun

**现象**: 使用 `omp parallel sections` (3 线程 capture/process/playback) 时大量 xrun

**原因**: 128 frame 周期 @ 48k = 2.67ms, OpenMP 同步屏障抖动用完周期预算

**解决**:
1. 帧大小从 128 → 256 (周期 5.33ms, 更宽容)
2. 测量程序改为单线程顺序: `readi → process → writei`

**参数影响**:
| 帧大小 | 延迟 | xrun 风险 |
|--------|------|----------|
| 128 | 2.67 ms | 高 (多线程) |
| 256 | 5.33 ms | 低 |
| 512 | 10.67 ms | 很低 (延迟不适合 ANC) |

**相关文件**:
- `Headers/constants.h` — `PLAY_FRAMES_PER_PERIOD`, `CAP_FRAMES_PER_PERIOD`

---

### 5. ANC 放大噪声 (负衰减) — S(z) 次级路径系数错误

**现象**: ANC ON 时误差麦 RMS 比 ANC OFF 时高 6-9 dB (噪声被放大)

**原因**: `FX_FILTER_COEFFS` (FXLMS 的 S(z) 滤波器) 来自原项目旧硬件 (RPi 3A+ 直连 MEMS 麦), 与 WM8960 HAT 的声学路径完全不同。错误的 S(z) 导致:
- FxLMS 滤波方向错误
- LMS 系数更新指向错误方向
- 收敛失效 → 发散/放大

**临时修复**: S(z) 改为脉冲响应 `{1.0, 0, 0, ...}`, FxLMS 退化为标准 LMS

```cpp
// constants.h
const std::array<sample_type, FX_FILTER_LENGTH> FX_FILTER_COEFFS = []{
    std::array<sample_type, FX_FILTER_LENGTH> arr{};
    arr[0] = 1.0f;
    return arr;
}();
```

**永久修复**: 运行 `secPath` (离线次级路径建模) 实测扬声器→误差麦的脉冲响应, 替换 FX_FILTER_COEFFS

**相关文件**:
- `Headers/constants.h`
- `Mains/offline_sec_path_modelling.cpp`
- `Scripts/coeffs_to_cpp_array.py`

---

### 6. sine_anc_test 架构缺陷 — 同一扬声器播噪声+抗噪

**问题**: 原 `sine_anc_test.cpp` 设计为同一扬声器同时播放测试正弦波"噪声" + FxLMS 抗噪信号。这在非隔离声学环境下形成正反馈环路, ANC 无法收敛。

**正确设计**:
- 扬声器仅播 FxLMS 输出的抗噪信号
- 噪声来自外部独立声源 (手机播放纯音 / 环境噪声)
- 参考麦 (耳机外侧) 拾取噪声, 误差麦 (耳机内侧) 测残留

**最终架构**:
```
外部噪声源 (手机 200Hz)
    ↓ (声学路径)
[参考麦克风] (WM8960 ADC L)
    ↓
[DC Removal + FxLMS ANC] → 抗噪信号
    ↓
[扬声器] (WM8960 DAC) → 进入耳机
    ↓ (次级声学路径 S(z))
[误差麦克风] (WM8960 ADC R) → 残差测量
```

**相关文件**:
- `Mains/sine_anc_test.cpp` (已修改为只播抗噪 + 外部噪声源)

---

## 参数配置汇总

### constants.h 当前值

| 参数 | 值 | 说明 |
|------|-----|------|
| SAMPLE_RATE | 48000 | WM8960 原生, 实际协商为 48001 |
| FILTER_LENGTH | 256 | LMS/FxLMS 自适应滤波器阶数 |
| FX_FILTER_LENGTH | 156 | 次级路径 S(z) 阶数 |
| LMS_LEAK_FACTOR | 0.99999 | 泄漏 LMS, 防系数漂移 |
| LMS_STEP_SIZE | 0.05 | 步长 (原 0.1, 减半防发散) |
| SEC_PATH_LMS_STEP_SIZE | 0.01 | 次级路径建模步长 |
| OUTPUT_GAIN | 0.5 | 输出衰减 -6dB, 保护听力 |
| PLAY_FRAMES_PER_PERIOD | 256 | 每帧 256 采样 |
| CAP_FRAMES_PER_PERIOD | 256 | 同上 |
| NR_OF_CHANNELS | 2 | 立体声 |
| BUFFER_SAMPLE_SIZE | 512 | 256帧 × 2声道 |

### ALSA 格式

| 项 | 值 |
|----|-----|
| 格式 | S24_3LE (降级可用 S16_LE) |
| 访问 | RW Interleaved |
| 采样率 | 48001 (实际) |

---

## 声道映射

```
WM8960 ADC Left  (cap_buf[偶数]) → 参考麦克风 (耳机外侧)
WM8960 ADC Right (cap_buf[奇数]) → 误差麦克风 (耳机内侧)
WM8960 DAC Left  → 左扬声器 (播放抗噪信号)
WM8960 DAC Right → 右扬声器 (播放抗噪信号)
```

---

## 测试步骤 (Step 1-4)

### Step 1: 硬件检测
```bash
sudo ./wm8960_test
# 期望: 30 秒 0 xrun
```

### Step 2: 环回 (同 Step 1)
```bash
sudo ./wm8960_test
```

### Step 3: 次级路径测量
```bash
sudo ./secPath 1500 0.03 | python3 Scripts/coeffs_to_cpp_array.py
# 复制输出到 constants.h FX_FILTER_COEFFS, 重建
```

### Step 4: 单频降噪验证
```bash
# 手机播放 200 Hz 纯音, 放在耳机参考麦旁
sudo ./sine_anc_test 200 12
# 期望: ANC ON 比 OFF 低 ≥ 8 dB
```

---

## 构建命令

```bash
mkdir -p build && cd build
cmake .. && make -j4
```

可构建目标:
| 二进制 | 用途 |
|--------|------|
| `wm8960_test` | I2C 检测 + ALSA 环回 |
| `ffANC` | 实时前馈 ANC |
| `sine_anc_test` | 单频降噪验证 |
| `secPath` | 离线次级路径建模 |
| `ffANC_secpath` | 前馈 + 在线次级路径 |
| `hybrid_anc` | 混合 ANC |
| `subFFANC` | 子带 ANC |
