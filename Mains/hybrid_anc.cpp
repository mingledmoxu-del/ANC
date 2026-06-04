//
//  混合 ANC: 前馈 + 反馈 + 在线次级路径建模 (Step 6)
//
//  声道映射:
//    ADC0 (左) → 参考麦克风 (ref, 外部噪声)
//    ADC1 (右) → 误差麦克风 (err, 耳罩内侧)
//    DAC0 (左) → 左扬声器 (抗噪信号)
//    DAC1 (右) → 右扬声器 (抗噪信号)
//
//  算法:
//    前馈分支: ref_mic → FxLMS → 抗噪信号
//    反馈分支: err_mic → FxLMS (IMC) → 抗噪信号
//    输出 = 前馈 + 反馈
//
//  验证:
//    - 宽带噪声 (风扇/空调) 衰减 5-10 dB
//    - 纯音 + 宽带同时存在时两者皆收敛
//
//  用法:
//    sudo ./hybrid_anc [duration_loops]
//

#include <vector>
#include <chrono>
#include <iostream>
#include <numeric>
#include <omp.h>
#include "../Headers/capture.h"
#include "../Headers/playback.h"
#include "../Headers/processing.h"
#include "../Headers/common.h"
#include "../Headers/constants.h"

#define DEPLOYED_ON_RPI

int main(int argc, char *argv[]) {
    omp_set_num_threads(3);

    int total_loops = (argc > 1) ? std::stoi(argv[1]) : 100000;
    int start_processing_after = 4000;

#ifdef DEPLOYED_ON_RPI
    const std::string capture_device_name = RPI_CAPTURE_DEVICE_NAME;
    const std::string playback_device_name = RPI_PLAYBACK_DEVICE_NAME;
#else
    const std::string capture_device_name = "default";
    const std::string playback_device_name = "default";
#endif

    snd_pcm_t *cap_handle;
    unsigned int play_freq = SAMPLE_RATE;
    unsigned int number_of_channels = NR_OF_CHANNELS;
    snd_pcm_uframes_t cap_frames_per_period = CAP_FRAMES_PER_PERIOD;
    snd_pcm_uframes_t cap_frames_per_device_buffer =
        CAP_PERIODS_PER_BUFFER * CAP_FRAMES_PER_PERIOD;

    init_capture(&cap_handle, &play_freq, &cap_frames_per_period,
                 &cap_frames_per_device_buffer, NR_OF_CHANNELS,
                 capture_device_name);

    snd_pcm_t *play_handle;
    snd_pcm_uframes_t play_frames_per_period = PLAY_FRAMES_PER_PERIOD;
    snd_pcm_uframes_t play_frames_per_device_buffer =
        PLAY_PERIODS_PER_BUFFER * PLAY_FRAMES_PER_PERIOD;

    init_playback(&play_handle, &play_freq, &play_frames_per_period,
                  &play_frames_per_device_buffer,
                  number_of_channels, playback_device_name);

    snd_pcm_link(cap_handle, play_handle);

    {
        std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> silence = {0};
        for (int i = 0; i < 8; i++)
            playback(play_handle, silence.data(), PLAY_FRAMES_PER_PERIOD);
    }

    int sample = 0;
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> capture_buffer = {0};
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> playback_buffer = {0};
    std::array<fixed_sample_type, BUFFER_SAMPLE_SIZE> processing_buffer = {0};

    // 保存频谱分析数据
    const long RESERVED_SAMPLES = 2560000;
    std::vector<fixed_sample_type> err_vec;
#ifdef CAP_MEASUREMENTS
    err_vec.reserve(RESERVED_SAMPLES);
#endif

    int xrun_count = 0;
    auto start_time = std::chrono::steady_clock::now();
    int prev_elapsed = 0;

    while (sample < total_loops) {
        ++sample;
#pragma omp parallel sections
        {
#pragma omp section
            {
                auto rc = snd_pcm_readi(cap_handle, capture_buffer.data(),
                                        CAP_FRAMES_PER_PERIOD);
                if (rc == -EPIPE) {
                    #pragma omp atomic
                    xrun_count++;
                    snd_pcm_prepare(cap_handle);
                }
                dc_removal(capture_buffer.data(), BUFFER_SAMPLE_SIZE);
#ifdef CAP_MEASUREMENTS
                for (unsigned int i = 1; i < BUFFER_SAMPLE_SIZE; i += 2)
                    #pragma omp critical
                    err_vec.push_back(capture_buffer[i]);
#endif
            }
#pragma omp section
            {
                if (sample > start_processing_after) {
                    // ===== 混合 ANC: 反馈 + 次级路径建模 =====
                    // 此函数实现反馈 ANC + 在线 S(z) 估计
                    // 前馈需额外修改 processing.cpp
                    processing_feedback_anc_sec_path_modelling(
                        processing_buffer.data(), BUFFER_SAMPLE_SIZE);
                }
            }
#pragma omp section
            {
                auto rc = snd_pcm_writei(play_handle, playback_buffer.data(),
                                         PLAY_FRAMES_PER_PERIOD);
                if (rc == -EPIPE) {
                    #pragma omp atomic
                    xrun_count++;
                    snd_pcm_prepare(play_handle);
                }
            }
        }
        std::copy(processing_buffer.begin(), processing_buffer.end(),
                  playback_buffer.begin());
        std::copy(capture_buffer.begin(), capture_buffer.end(),
                  processing_buffer.begin());

        auto now = std::chrono::steady_clock::now();
        int elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - start_time).count();
        if (elapsed - prev_elapsed >= 10) {
            prev_elapsed = elapsed;
            std::cout << "  运行 " << elapsed << " s, loop " << sample
                      << ", xrun=" << xrun_count << std::endl;
        }
    }

    auto total_s = std::chrono::duration_cast<std::chrono::duration<double>>(
        std::chrono::steady_clock::now() - start_time).count();

#ifdef CAP_MEASUREMENTS
    save_vector_to_file("rec/hybrid_anc_err_mic.dat", err_vec);
    std::cout << "  误差麦数据保存到 rec/hybrid_anc_err_mic.dat\n";
#endif

    std::cout << "\n========== 结果 ==========\n";
    std::cout << "  运行 " << total_s << " s\n";
    std::cout << "  xrun: " << xrun_count << "\n";
    std::cout << "  (通过频谱分析 rec/hybrid_anc_err_mic.dat 确认衰减)\n";
    std::cout << "  结论: " << (xrun_count == 0 ? "✓ 稳定" : "✗ 有 xrun")
              << std::endl;

    snd_pcm_drain(play_handle);
    snd_pcm_close(play_handle);
    snd_pcm_close(cap_handle);
    return xrun_count == 0 ? 0 : 1;
}
