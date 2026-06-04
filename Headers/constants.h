//
// 由 pitersk 于 18.10.23 创建。
//

#ifndef RPIANC_CONSTANTS_H
#define RPIANC_CONSTANTS_H

#include "common.h"

// ===== WM8960 HAT 专用配置 (RPi 4B) =====
const std::string                               RPI_CAPTURE_DEVICE_NAME  = "plughw:2,0";
const std::string                               RPI_PLAYBACK_DEVICE_NAME = "plughw:2,0";
const unsigned int                              SAMPLE_RATE              = 48000;   // WM8960 原生 48k, 减少 SRC
const size_t                                    NR_OF_CHANNELS           = 2;
const long unsigned int                         FILTER_LENGTH            = 256;
const long unsigned int                         FX_FILTER_LENGTH         = 156;
const float                                     LMS_LEAK_FACTOR          = 0.99999f;
const sample_type                               LMS_STEP_SIZE            = 0.05f;   // RPi 4B 更快, 步长可稍小
const sample_type                               SEC_PATH_LMS_STEP_SIZE   = 0.01f;
const float                                     DC_REDUCTION_VALUE       = 0.0f;
const float                                     INPUT_SCALING            = 1.0f;
const float                                     OUTPUT_GAIN              = 0.5f;    // 初始 -6dB 保护听力
const float                                     DC_REMOVAL_ALPHA         = 0.95f;
// 脉冲响应 S(z) = {1, 0, 0, ...} → FxLMS 退化为标准 LMS
// TODO: Step 3 实测后替换为真实次级路径系数
const std::array<sample_type, FX_FILTER_LENGTH> FX_FILTER_COEFFS = []{
    std::array<sample_type, FX_FILTER_LENGTH> arr{};
    arr[0] = 1.0f;
    return arr;
}();

// 帧大小: 256 frames @ 48k = 5.33 ms
// 若需更低延迟, 改 128 但确保线程调度无欠载
const size_t PLAY_FRAMES_PER_PERIOD  = 256;
const size_t PLAY_PERIODS_PER_BUFFER = 32;     // 缓冲深度 = 256*32 = 8192 frames
const size_t CAP_FRAMES_PER_PERIOD   = 256;
const size_t CAP_PERIODS_PER_BUFFER  = 32;
const size_t BUFFER_SAMPLE_SIZE      = CAP_FRAMES_PER_PERIOD * NR_OF_CHANNELS;
const size_t ANTYALIAS_FILTER_LENGTH = 25;

const std::array<sample_type, ANTYALIAS_FILTER_LENGTH> ANTYALIAS_FILTER_COEFFS = {
    -0.003435686952890325, -0.01751077870060456, -0.026279252493397534, -0.03867294334125027,
    -0.04489853867141257,  -0.04129849881990903, -0.02369414288555558,  0.008689449583268304,
    0.0528611827566588,    0.10205535788333459,  0.14711173575981126,   0.1787700475772505,
    0.19016556471025275,   0.1787700475772505,   0.14711173575981126,   0.10205535788333459,
    0.0528611827566588,    0.008689449583268304, -0.02369414288555558,  -0.04129849881990903,
    -0.04489853867141257,  -0.03867294334125027, -0.026279252493397534, -0.01751077870060456,
    -0.003435686952890325};

#endif // RPIANC_CONSTANTS_H
