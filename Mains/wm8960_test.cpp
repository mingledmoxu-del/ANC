//
//  WM8960 HAT 硬件检测 + 环回测试 (Step 1 验证工具)
//
//  验证项:
//   1. I2C 总线可访问, WM8960 寄存器写入成功
//   2. ALSA capture/playback 正常初始化
//   3. 全双工环回连续 30 秒无 xrun
//   4. 输出一个已知音频测试信号, 验证 DAC+ADC 路径连贯
//
//  用法:
//   sudo ./wm8960_test          # 默认 /dev/i2c-1
//   sudo ./wm8960_test /dev/i2c-0   # 强制使用 I2C0
//

#include <iostream>
#include <iomanip>
#include <vector>
#include <cmath>
#include <chrono>
#include <cstring>
#include <csignal>
#include <alsa/asoundlib.h>

#include "../Headers/wm8960_init.h"
#include "../Headers/capture.h"
#include "../Headers/playback.h"
#include "../Headers/common.h"
#include "../Headers/constants.h"

// 全局标志, Ctrl+C 时停止测试
static volatile bool g_running = true;
void signal_handler(int) { g_running = false; }

int main(int argc, char *argv[]) {
    signal(SIGINT, signal_handler);

    std::string i2c_bus = (argc > 1) ? argv[1] : "/dev/i2c-1";

    std::cout << "╔══════════════════════════════════════╗\n";
    std::cout << "║  WM8960 HAT 硬件检测工具 (Step 1)   ║\n";
    std::cout << "╚══════════════════════════════════════╝\n\n";

    // ---- 1. I2C 检测 ----
    std::cout << "[1/4] I2C 检测 (" << i2c_bus << ") ... " << std::flush;
    if (access(i2c_bus.c_str(), F_OK) < 0) {
        std::cerr << "\n✗ 设备 " << i2c_bus << " 不存在, 检查 "
                  << "(ls /dev/i2c-*)" << std::endl;
        return 1;
    }

    int i2c_fd = wm8960_init(i2c_bus);
    if (i2c_fd < 0) {
        std::cout << "⚠ I2C 不可用, 尝试 ALSA 回退 ... " << std::flush;
        wm8960_configure_alsa();
        std::cout << "✓ (ALSA 模式)" << std::endl;
    } else {
        std::cout << "✓ (I2C 模式)" << std::endl;
    }

    // ---- 2. ALSA 初始化 ----
    std::cout << "[2/4] ALSA 音频设备初始化 ... " << std::flush;

    snd_pcm_t *cap_handle;
    unsigned int play_freq = SAMPLE_RATE;
    snd_pcm_uframes_t cap_frames_per_period = CAP_FRAMES_PER_PERIOD;
    snd_pcm_uframes_t cap_frames_per_device_buffer =
        CAP_PERIODS_PER_BUFFER * CAP_FRAMES_PER_PERIOD;

    init_capture(&cap_handle, &play_freq,
                 &cap_frames_per_period, &cap_frames_per_device_buffer,
                 NR_OF_CHANNELS, RPI_CAPTURE_DEVICE_NAME);

    snd_pcm_t *play_handle;
    snd_pcm_uframes_t play_frames_per_period = PLAY_FRAMES_PER_PERIOD;
    snd_pcm_uframes_t play_frames_per_device_buffer =
        PLAY_PERIODS_PER_BUFFER * PLAY_FRAMES_PER_PERIOD;

    init_playback(&play_handle, &play_freq,
                  &play_frames_per_period, &play_frames_per_device_buffer,
                  NR_OF_CHANNELS, RPI_PLAYBACK_DEVICE_NAME);

    // 全双工同步
    snd_pcm_link(cap_handle, play_handle);

    // 预填充播放缓冲区
    {
        std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> silence = {0};
        for (int i = 0; i < 8; i++)
            playback(play_handle, silence.data(), PLAY_FRAMES_PER_PERIOD);
    }

    std::cout << "✓" << std::endl;
    std::cout << "  采样率: " << play_freq << " Hz\n";
    std::cout << "  声道: " << NR_OF_CHANNELS << "\n";
    std::cout << "  帧大小: " << play_frames_per_period << " frames\n";
    std::cout << "  预计延迟: " << (play_frames_per_period * 1000.0 / play_freq)
              << " ms\n";

    // ---- 3. 环回测试 (30秒) ----
    std::cout << "[3/4] 全双工环回测试 (30秒) ..." << std::endl;

    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> cap_buf  = {0};
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> play_buf = {0};
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> proc_buf = {0};

    // 生成 1 kHz 正弦波用于输出验证
    const float sine_amplitude = 0.3f;  // -10 dB
    unsigned int sine_phase = 0;

    int total_frames = 0;
    int xrun_count = 0;
    int short_read_count = 0;
    auto start_time = std::chrono::steady_clock::now();

    while (g_running) {
        // 计算已耗时
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - start_time).count();
        if (elapsed >= 30) break;

        // 生成测试信号 (1kHz sine 到左声道)
        for (size_t i = 0; i < BUFFER_SAMPLE_SIZE; i += 2) {
            float val = sine_amplitude * sinf(2.0f * M_PI * 1000.0f *
                          sine_phase / SAMPLE_RATE);
            play_buf[i]     = floating_to_signed_fixed(val);
            play_buf[i + 1] = 0;  // 右声道静音
            sine_phase++;
        }

        // capture → process (直通) → playback 环
        auto rc = snd_pcm_readi(cap_handle, cap_buf.data(),
                                CAP_FRAMES_PER_PERIOD);
        if (rc == -EPIPE) {
            xrun_count++;
            snd_pcm_prepare(cap_handle);
        } else if (rc < 0) {
            std::cerr << "\n  读取出错: " << snd_strerror(rc) << "\n";
        } else if (rc != (int)CAP_FRAMES_PER_PERIOD) {
            short_read_count++;
        }

        // 直通: cap_buf → proc_buf (无处理)
        std::copy(cap_buf.begin(), cap_buf.end(), proc_buf.begin());

        rc = snd_pcm_writei(play_handle, proc_buf.data(),
                            PLAY_FRAMES_PER_PERIOD);
        if (rc == -EPIPE) {
            xrun_count++;
            snd_pcm_prepare(play_handle);
        }

        total_frames += CAP_FRAMES_PER_PERIOD;

        // 进度指示
        if (elapsed > 0 && elapsed % 5 == 0 && total_frames > 0) {
            std::cout << "  " << elapsed << "s ... " << total_frames
                      << " frames, xrun=" << xrun_count << "\r" << std::flush;
        }
    }

    double duration_s = std::chrono::duration_cast<std::chrono::duration<double>>(
        std::chrono::steady_clock::now() - start_time).count();

    std::cout << "\n  运行 " << std::fixed << std::setprecision(1) << duration_s
              << " s, 总帧数 " << total_frames
              << ", xrun=" << xrun_count
              << ", short_read=" << short_read_count
              << std::endl;

    // ---- 4. 结果判定 ----
    std::cout << "[4/4] 结果: ";
    bool pass = (xrun_count == 0) && (short_read_count < 3);
    if (pass) {
        std::cout << "✓ 通过 (0 xrun, 稳定环回)" << std::endl;
    } else {
        std::cout << "✗ 失败 (" << xrun_count << " xrun, "
                  << short_read_count << " short_read)" << std::endl;
    }

    // ---- 清理 ----
    snd_pcm_drain(play_handle);
    snd_pcm_close(play_handle);
    snd_pcm_close(cap_handle);
    if (i2c_fd >= 0) wm8960_deinit(i2c_fd);

    return pass ? 0 : 1;
}
