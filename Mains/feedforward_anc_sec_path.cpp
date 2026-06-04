//
//  前馈 ANC + 在线次级路径建模 (Step 5)
//
//  与 feedforward_anc.cpp 相同, 但使用
//  processing_feedforward_anc_sec_path_modelling()
//  持续跟踪声路变化
//
//  验证:
//    - 稳定运行 10 分钟, 降噪不退化
//    - 干扰 (拍手/挪动耳机) 后 2-3 秒恢复
//
//  用法:
//    sudo ./ffANC_secpath [duration_samples]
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
            }
#pragma omp section
            {
                if (sample > start_processing_after) {
                    // ===== 在线次级路径建模 =====
                    processing_feedforward_anc_sec_path_modelling(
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
        // 交换 buffer
        std::copy(processing_buffer.begin(), processing_buffer.end(),
                  playback_buffer.begin());
        std::copy(capture_buffer.begin(), capture_buffer.end(),
                  processing_buffer.begin());

        // 进度报告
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

    std::cout << "\n========== 结果 ==========\n";
    std::cout << "  运行 " << total_s << " s\n";
    std::cout << "  总采样 " << sample << "\n";
    std::cout << "  xrun: " << xrun_count << "\n";
    std::cout << "  结论: " << (xrun_count == 0 ? "✓ 稳定" : "✗ 有 xrun")
              << std::endl;

    snd_pcm_drain(play_handle);
    snd_pcm_close(play_handle);
    snd_pcm_close(cap_handle);

    return xrun_count == 0 ? 0 : 1;
}
