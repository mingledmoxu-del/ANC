# Python ANC 开发记录

> 从零开发 Python 版 FxLMS 主动降噪系统，部署到树莓派 4B + WM8960 HAT

---

## 硬件环境

| 项 | 值 |
|---|-----|
| 开发机 | Windows (Python 3.12, paramiko SSH) |
| 编译/测试机 | Ubuntu Server 22.04 @ 192.168.137.87 (omo / 123) |
| 目标机 | Raspberry Pi 4 Model B Rev 1.5 @ 192.168.137.22 (omo / 123) |
| 音频 HAT | WM8960 Codec (ALSA card 2: `wm8960-soundcard`) |
| 麦克风 | 板载 MEMS × 2 (参考麦=ADC L, 误差麦=ADC R) |
| 扬声器 | 板载 × 2 (DAC L+R) |

---

## 项目结构

```
python_anc/
├── config.py           # 全部可调参数 (采样率/滤波器阶数/步长/增益等)
├── dsp.py              # FIR / LMS / FxLMS / DCRemoval 核心类
├── audio_engine.py     # sounddevice 回调式实时引擎 (向量化块 FxLMS)
├── sec_path.py         # 次级路径 S(z) 离线建模 (白噪声+LMS辨识)
├── main.py             # CLI 入口: run / measure / record / devices
└── requirements.txt    # numpy, sounddevice
```

---

## 开发时间线

### Phase 1: 算法实现 (Windows 本地)

1. 实现 FIR 滤波器、LMS 自适应滤波器、FxLMS 滤波器、DC Removal
2. 纯 numpy，逐采样 per-sample 处理
3. 符号约定与 C++ 原项目一致: `w -= μ · e · x_buf`

### Phase 2: 部署到树莓派

1. 通过 paramiko SSH 连接 (用户名 `omo`, 密码 `123`)
2. 安装依赖: `pip3 install numpy sounddevice --break-system-packages`
3. 安装系统库: `sudo apt-get install libportaudio2`
4. 上传代码到 `/tmp/python_anc/`
5. 发现 WM8960 **耳机音量被静音** (numid=11 HP Vol = 0) → `amixer -c 2 cset numid=11 115,115`

### Phase 3: xrun 问题排查与修复

**问题**: 逐采样 Python for 循环中每采样调用 2 次 `np.dot`，512 采样 × 2 = 1024 次 dot/帧。
ARM64 上每次 dot ~20μs，总耗时 **24ms/帧**，远超 11.6ms 预算 → 99% xrun。

**修复**: 改为 **Block FxLMS** (向量化块处理)

| 操作 | 逐采样 | 块处理 |
|------|--------|--------|
| S(z) 滤波 | 512 × np.dot | 1 × np.convolve |
| 抗噪输出 | 512 × np.dot | 1 × np.convolve |
| 梯度计算 | 512 × 向量操作 | 1 × np.correlate |
| 权重更新 | 每采样 | 块结束 1 次 |
| **耗时** | **24 ms** | **~1-2 ms** ✅ |

关键: 权重在块内冻结，块结束时批量梯度更新。

**遇到的子问题**:
- `np.convolve(mode='valid')` 输出长度 = len(input)-len(kernel)+1，需正确管理历史缓冲长度 (L-1 和 S_len-1)
- `np.correlate` 梯度提取: lag 方向需用 `g_full[N-1::-1][:L]` (倒序)，而非 `g_full[N-1:N-1+L]`
- 块 LMS 步长需注意: 梯度 g 是 N 个采样的累加和，等效步长 ≠ 逐采样 μ

### Phase 4: 啸叫 (Howling) 问题

**根因分析**:
1. S(z) 初始为脉冲响应 [1,0,0,...] → FxLMS 退化为标准 LMS，无次级路径补偿
2. 扬声器→误差麦存在声学反馈环路，S(z) 模型错误导致正反馈
3. 块 LMS 梯度累积放大权重更新幅度

**修复措施**:
- S(z) 加延迟: 6 采样 (~0.14ms)
- 降步长 μ: 0.05 → 0.005 → 0.001 → 0.0002
- 降增益: 0.5 → 0.1 → 0.05
- 加强泄露: leak 0.99999 → 0.999 → 0.99
- 输出硬限幅 ±0.8，权重钳位 ±2.0
- WM8960 关闭 ALC、3D、噪声门、ADC HPF

### Phase 5: S(z) 次级路径实测

运行 `python main.py measure --duration 5 --volume 0.02`:

- 播放白噪声探测 (2% 音量)
- LMS 在线辨识扬声器→误差麦脉冲响应
- 结果: **峰值在 103 采样 (2.34ms)**，原始峰值 0.002472
- 归一化: 峰值缩放至 1.0
- 保存到 `s_filter_coeffs_norm.npy`

### Phase 6: 降噪效果验证

| 阶段 | 环境 dB | 手机 300Hz dB | ANC ON dB | 效果 |
|------|---------|---------------|-----------|------|
| 开环测试 | 53 | 60 | 可闻反相 | 音频链路通 ✅ |
| LMS (S=延迟6采样) | 53 | 60 | 67 | 放大 ❌ |
| LMS (S=实测未归一化) | 53 | 60 | ~60 | 无效果 ❌ |
| LMS (S=实测归一化) | 53 | 60 | 70+ | 放大+啸叫 ❌ |
| LMS (S=实测归一化反相) | 待测 | 待测 | 待测 | RMS 从-25→-35 dBFS ↓ |

---

## 当前状态

### ✅ 已解决
- 音频 I/O 链路: 采集 → 处理 → 播放 全链路正常
- 实时性: 0 xrun, Block FxLMS 向量化方案在 ARM64 上 ~1-2ms/帧
- 啸叫控制: 通过降步长/降增益/加强泄露/限幅 可稳定运行
- S(z) 测量: 可离线辨识次级路径脉冲响应
- WM8960 配置: amixer 正确设置 HP 音量/输入增益/ALC/3D

### ❌ 待解决
1. **降噪效果未达标**: 当前 ANC ON 时噪声放大而非抵消
   - 可能原因: S(z) 相位未对准、梯度符号需进一步验证
   - 最后一次测试 (S反相) 显示 RMS 从 -25→-35 dBFS 改善，但未用分贝计确认
2. **信号消失后啸叫**: 手机停止播放纯音后权重过度增长导致啸叫
   - 需加入自适应步长或信号检测 (VAD)
3. **S(z) 测量精度**: 2% 探测音量可能太弱，白噪声 SNR 不足
   - 可尝试 5% 音量或扫频信号
4. **块 LMS 与逐采样收敛差异**: 块内冻结权重的收敛特性需进一步分析

---

## 关键命令速查

```bash
# SSH 到树莓派
ssh omo@192.168.137.22  # 密码 123

# 部署代码
# (通过 deploy.py 自动完成)

# WM8960 配置
amixer -c 2 cget numid=11          # 查看 HP 音量
amixer -c 2 cset numid=11 115,115  # 设置 HP 音量

# ANC 运行
cd /tmp/python_anc
python3 main.py devices            # 列出音频设备
python3 main.py run --duration 20  # 实时 ANC (20秒)
python3 main.py run --no-anc --duration 10  # ANC OFF (基准)
python3 main.py measure --duration 5 --volume 0.03  # 测 S(z)

# 查看 ALSA 声卡
cat /proc/asound/cards             # WM8960 = card 2
```

---

## 参数演进表

| 参数 | 初始值 | 当前值 | 原因 |
|------|--------|--------|------|
| SAMPLE_RATE | 48000 | 44100 | WM8960 默认 44100, 48000 导致 xrun |
| FRAMES_PER_CHUNK | 256 | 512 | 增大缓冲降低 xrun 风险 |
| FILTER_LENGTH | 256 | 256 | 未变 |
| FX_FILTER_LENGTH | 156 | 156 | 未变 |
| LMS_STEP_SIZE | 0.05 | 0.001 | 防啸叫 |
| LMS_LEAK_FACTOR | 0.99999 | 0.999 | 加速权重衰减, 防啸叫 |
| OUTPUT_GAIN | 0.5 | 0.15 | 防啸叫 |
| DC_REMOVAL_ALPHA | 0.95 | 0.95 | 未变 |
| S(z) 模型 | [1,0,0...] | 实测+归一化+反相 | 需验证 |
| 处理模式 | 逐采样 | 块 FxLMS | 性能: 24ms → 1ms |

---

## 本地辅助脚本

| 文件 | 用途 |
|------|------|
| `deploy.py` | paramiko 一键部署到两台机器 |
| `deploy_and_test.py` | 部署+测试 (旧版) |
| `test_ssh.py` | SSH 连通性测试 |
| `test_keys.py` | SSH 密钥测试 |
| `patch_config.py` | 更新 Pi 上 config.py 的 S(z) |
| `norm_s_filter.py` | 归一化 S(z) 系数 |
| `flip_sz.py` | 翻转 S(z) 符号 |
| `ansible/` | Ansible 部署文件 (Windows 不可用) |
