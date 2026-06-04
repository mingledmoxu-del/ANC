//
//  ANC 效果验证 (Step 4)
//
//  扬声器只播抗噪信号 (processing_feedforward_anc 输出)
//  噪声来自环境 / 手机放音
//
//  测试方法:
//    1. 戴好耳机, 在参考麦 (耳机外侧) 附近用手机播放 200 Hz 纯音
//    2. 前 4 秒 ANC 关闭 → 记录 baseline
//    3. 后 8 秒 ANC 开启 → 记录降噪后
//    4. 对比误差麦 RMS 衰减
//
//  用法:
//    sudo ./sine_anc_test [freq] [duration_s]
//    sudo ./sine_anc_test 300 15
//

#include <iostream>
#include <iomanip>
#include <vector>
#include <cmath>
#include <csignal>
#include <algorithm>
#include <alsa/asoundlib.h>

#include "../Headers/capture.h"
#include "../Headers/playback.h"
#include "../Headers/processing.h"
#include "../Headers/common.h"
#include "../Headers/constants.h"

static volatile bool g_running = true;
void signal_handler(int) { g_running = false; }

double rms_db(const std::vector<fixed_sample_type> &s, size_t start, size_t n) {
    if (n == 0 || start + n > s.size()) return -INFINITY;
    double sum = 0;
    for (size_t i = start; i < start + n; ++i) {
        double v = signed_fixed_to_floating(s[i]);
        sum += v * v;
    }
    return 20.0 * std::log10(std::sqrt(sum / n) + 1e-10);
}

int main(int argc, char *argv[]) {
    signal(SIGINT, signal_handler);

    double freq = (argc > 1) ? std::stod(argv[1]) : 200.0;
    int duration_s = (argc > 2) ? std::stoi(argv[2]) : 12;

    std::cout << "ANC 验证: 参考麦附近放 " << freq << " Hz 纯音\n"
              << "前 " << (duration_s/3) << "s OFF, 后 " << (duration_s*2/3)
              << "s ON\n帧=" << CAP_FRAMES_PER_PERIOD
              << " fs=" << SAMPLE_RATE << "\n\n";

    // ---- ALSA 初始化 ----
    snd_pcm_t *cap_handle, *play_handle;
    unsigned int rate = SAMPLE_RATE;
    snd_pcm_uframes_t cap_period = CAP_FRAMES_PER_PERIOD;
    snd_pcm_uframes_t cap_bufsz  = CAP_PERIODS_PER_BUFFER * CAP_FRAMES_PER_PERIOD;
    init_capture(&cap_handle, &rate, &cap_period, &cap_bufsz, NR_OF_CHANNELS, RPI_CAPTURE_DEVICE_NAME);

    snd_pcm_uframes_t play_period = PLAY_FRAMES_PER_PERIOD;
    snd_pcm_uframes_t play_bufsz  = PLAY_PERIODS_PER_BUFFER * PLAY_FRAMES_PER_PERIOD;
    init_playback(&play_handle, &rate, &play_period, &play_bufsz, NR_OF_CHANNELS, RPI_PLAYBACK_DEVICE_NAME);

    // 预填充播放缓冲区
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> sil = {0};
    for (int i = 0; i < 8; i++) playback(play_handle, sil.data(), PLAY_FRAMES_PER_PERIOD);

    // 启动播放, 然后准备采集 (不 link — WM8960 驱动 link 有 xrun 问题)
    snd_pcm_start(play_handle);
    usleep(10000);  // 等 10ms 让播放稳定
    snd_pcm_prepare(cap_handle);
    snd_pcm_start(cap_handle);

    // ---- Buffer ----
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> cap_buf  = {0};
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> play_buf = {0};
    std::vector<fixed_sample_type> err_samples;
    int tot_loops = duration_s * SAMPLE_RATE / CAP_FRAMES_PER_PERIOD;
    int anc_start = tot_loops / 3;
    int xrun = 0;

    for (int loop = 0; loop < tot_loops && g_running; ++loop) {
        // 1. capture
        auto rc = snd_pcm_readi(cap_handle, cap_buf.data(), CAP_FRAMES_PER_PERIOD);
        if (rc == -EPIPE) {
            xrun++;
            snd_pcm_prepare(cap_handle);
            snd_pcm_prepare(play_handle);
        }

        // 2. 记录误差麦 (R声道)
        if (rc >= 0) {
            for (size_t i = 1; i < BUFFER_SAMPLE_SIZE; i += 2)
                err_samples.push_back(cap_buf[i]);
        }

        // 3. ANC 处理 (原地改 cap_buf 为抗噪信号)
        if (loop >= anc_start)
            processing_feedforward_anc(cap_buf.data(), BUFFER_SAMPLE_SIZE);

        // 4. playback = 抗噪信号 (ANC on) 或 silence (ANC off)
        if (loop >= anc_start)
            std::copy(cap_buf.begin(), cap_buf.end(), play_buf.begin());
        else
            play_buf.fill(0);

        rc = snd_pcm_writei(play_handle, play_buf.data(), PLAY_FRAMES_PER_PERIOD);
        if (rc == -EPIPE) {
            xrun++;
            snd_pcm_prepare(play_handle);
            snd_pcm_prepare(cap_handle);
        }
    }

    // ---- 分析 ----
    size_t boundary = (size_t)anc_start * (BUFFER_SAMPLE_SIZE / 2);
    size_t n = err_samples.size();
    size_t b_n = std::min(boundary, n);
    size_t a_s = std::min(boundary + SAMPLE_RATE, n);
    size_t a_n = std::min((size_t)SAMPLE_RATE, n - a_s);

    double b_rms = rms_db(err_samples, 0, b_n);
    double a_rms = rms_db(err_samples, a_s, a_n);
    double att = b_rms - a_rms;

    std::cout << "\n--- 结果 ---\n"
              << "  ANC OFF: " << std::fixed << std::setprecision(1) << b_rms << " dBFS\n"
              << "  ANC ON:  " << a_rms << " dBFS\n"
              << "  衰减:    " << att << " dB\n"
              << "  xrun:    " << xrun << "\n";

    if (att >= 8.0)      std::cout << "✓ 通过\n";
    else if (att >= 3.0) std::cout << "⚠ 部分降噪\n";
    else                 std::cout << "✗ 未收敛\n";

    // 确保 rec/ 目录存在
    system("mkdir -p rec");
    save_vector_to_file("rec/anc_err.dat", err_samples);
    snd_pcm_drain(play_handle);
    snd_pcm_close(play_handle);
    snd_pcm_close(cap_handle);
    return att >= 8.0 ? 0 : 1;
}
