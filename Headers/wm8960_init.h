//
//  WM8960 HAT 初始化
//  适用于 RPi 4B + WM8960 音频 Codec 扩展板
//  寄存器定义基于 WM8960 Datasheet (Rev 4.3)
//

#ifndef RPIANC_WM8960_INIT_H
#define RPIANC_WM8960_INIT_H

#include <cstdint>
#include <string>
#include <vector>

// WM8960 I2C 地址 (7-bit)
constexpr uint8_t WM8960_I2C_ADDR = 0x1A;

// -------- 寄存器地址 --------
constexpr uint8_t REG_LEFT_INP_PGA      = 0x00;
constexpr uint8_t REG_RIGHT_INP_PGA     = 0x02;
constexpr uint8_t REG_LEFT_ADC_VOL      = 0x04;
constexpr uint8_t REG_RIGHT_ADC_VOL     = 0x05;
constexpr uint8_t REG_DAC_CTRL          = 0x06;
constexpr uint8_t REG_LEFT_DAC_VOL      = 0x07; // 左声道 DAC 数字音量
constexpr uint8_t REG_RIGHT_DAC_VOL     = 0x08; // 右声道 DAC 数字音量
constexpr uint8_t REG_CLOCKING_1        = 0x10;
constexpr uint8_t REG_CLOCKING_2        = 0x11;
constexpr uint8_t REG_IFACE_1           = 0x12; // Audio Interface 1 (I2S 格式)
constexpr uint8_t REG_IFACE_2           = 0x13; // Audio Interface 2
constexpr uint8_t REG_ALC_1             = 0x17; // ALC Control 1
constexpr uint8_t REG_ALC_2             = 0x18; // ALC Control 2
constexpr uint8_t REG_ALC_3             = 0x19; // ALC Control 3
constexpr uint8_t REG_NOISE_GATE        = 0x1A;
constexpr uint8_t REG_ADD_CTRL_1        = 0x1F; // Additional Control 1
constexpr uint8_t REG_ADD_CTRL_2        = 0x20; // Additional Control 2
constexpr uint8_t REG_ADD_CTRL_3        = 0x21; // Additional Control 3 (3D)
constexpr uint8_t REG_ADD_CTRL_4        = 0x22; // Additional Control 4
constexpr uint8_t REG_DAC_LIMIT_1       = 0x23; // DAC Limiter 1
constexpr uint8_t REG_LEFT_OUT_MIX      = 0x2C; // Left Output Mixer
constexpr uint8_t REG_RIGHT_OUT_MIX     = 0x2D; // Right Output Mixer
constexpr uint8_t REG_HP_OUT            = 0x2E; // Headphone Output
constexpr uint8_t REG_LOUT1_HP_VOL      = 0x2F; // LOUT1 / HP Volume
constexpr uint8_t REG_ROUT1_HP_VOL      = 0x30; // ROUT1 / HP Volume
constexpr uint8_t REG_LOUT2_SPK_VOL     = 0x31; // LOUT2 / SPK Volume
constexpr uint8_t REG_ROUT2_SPK_VOL     = 0x32; // ROUT2 / SPK Volume
constexpr uint8_t REG_PWR_MGMT_1        = 0x19; // Power Management 1 (注意: 别名冲突, 0x19 也是 ALC3)
constexpr uint8_t REG_PWR_MGMT_2        = 0x1A; // Power Management 2
constexpr uint8_t REG_GPIO              = 0x14;
constexpr uint8_t REG_CLASSD_CTRL_1     = 0x24; // Class D Control 1
constexpr uint8_t REG_CLASSD_CTRL_2     = 0x25; // Class D Control 2
constexpr uint8_t REG_CLASSD_CTRL_3     = 0x26; // Class D Control 3

// 修正: 寄存器映射版本差异 — 以下使用 Wolfson 官方寄存器编号
// (WM8960 寄存器地址实际为 7-bit, 部分地址因版本有别)
// 以下使用经 Waveshare WM8960 HAT 验证的地址
constexpr uint8_t REG_PWR1             = 0x19; // Power 1 (实际 0x19 = ALC3, 但 WM8960 复用)
constexpr uint8_t REG_PWR2             = 0x1A; // Power 2
constexpr uint8_t REG_MICBIAS          = 0x1C; // MICBIAS Control (实际为 Addr 0x1C, 非标准)

// -------- 配置结构 --------
struct Wm8960RegConfig {
    uint8_t reg;
    uint16_t value;  // 9-bit value
};

// 默认 ANC 初始化序列 (I2C 写入顺序)
// 每个条目: {寄存器地址, 9-bit 值}
// 取自 WM8960 数据手册 + Waveshare HAT 配置
const std::vector<Wm8960RegConfig> ANC_INIT_SEQUENCE = {
    // 1. 复位 codec (写入 0 到寄存器 0x0F 软复位)
    {0x0F, 0x000},

    // 2. 电源管理: 开启所需模块
    // PWR1: 开启 MICBIAS、左/右声道输入 PGA、左/右声道 ADC
    // PWR2: 开启左/右声道 DAC、左/右声道输出 (HP/SPK)
    {REG_PWR1, 0x1FF},   // 全开: MICB + L/R PGA + L/R ADC + L/R DAC + L/R OUT
    {REG_PWR2, 0x1FF},   // 全开: L/R Output Mixer + L/R SPK + L/R HP

    // 3. 关闭 ALC (自动电平控制) — ALC 会破坏 LMS 收敛
    {REG_ALC_1, 0x000},   // ALC 禁用
    {REG_ALC_2, 0x000},
    {REG_ALC_3, 0x000},

    // 4. 关闭噪声门
    {REG_NOISE_GATE, 0x000},

    // 5. 音频接口: I2S, 24-bit, 主/从模式
    // IFACE1: I2S 格式, 24-bit, 左/右声道交换禁用
    {(uint8_t)0x12, 0x07A},  // I2S format, 24bit data, slave mode

    // 6. 采样率: 48 kHz (MCLK=12.288 MHz @ 256fs)
    // CLOCKING1: SR=48k (MCLK=256fs), SYSCLK=MCLK
    {(uint8_t)0x10, 0x001},  // 48k, MCLK
    {(uint8_t)0x11, 0x000},

    // 7. 关闭所有 sidetone / loopback
    // 不把 ADC 混到 DAC — 否则 ANC 信号自抵消
    {(uint8_t)0x20, 0x000},  // ADD_CTRL2: 关闭 sidetone

    // 8. 关闭 3D 立体声增强
    {(uint8_t)0x21, 0x000},  // ADD_CTRL3: 3D = 0

    // 9. 输入配置: 关闭左右声道输入 PGA 混音器中的 extra 路径
    // 仅开启 LINPUT1/RINPUT1 (MEMS 麦通常接 IN1)
    // Left Input PGA: volume=0dB, LINPUT1 使能
    {REG_LEFT_INP_PGA,  0x017F},  // 左 PGA = 0dB, IN1 使能
    {REG_RIGHT_INP_PGA, 0x017F},  // 右 PGA = 0dB, IN1 使能

    // 10. ADC 音量: 0dB (默认)
    {REG_LEFT_ADC_VOL,  0x00C3},  // 左 ADC = 0dB, 不静音
    {REG_RIGHT_ADC_VOL, 0x00C3},  // 右 ADC = 0dB, 不静音

    // 11. DAC: 不静音, 音量 0dB
    // DAC_CTRL: 软静音解除, 左右独立音量
    {(uint8_t)0x06, 0x0000},  // DAC Control: disable mute
    {REG_LEFT_DAC_VOL,  0x01FF},  // 左 DAC = 0dB
    {REG_RIGHT_DAC_VOL, 0x01FF},  // 右 DAC = 0dB

    // 12. 输出混音器: DAC 直通到输出, 不混 ADC
    // 左输出混音器: 仅使能 L_DAC 到 L_OUT
    {REG_LEFT_OUT_MIX,  0x0017},  // 左输出: DAC 使能, 不使能其他混音输入
    {REG_RIGHT_OUT_MIX, 0x0017},  // 右输出: DAC 使能

    // 13. 耳机输出: 使能, 音量适中 (-20dB 起步保护听力)
    {REG_HP_OUT,        0x0000},  // 耳机输出使能
    {REG_LOUT1_HP_VOL,  0x007F},  // LOUT1 音量: -20dB (0x7F for ~-20dB)
    {REG_ROUT1_HP_VOL,  0x007F},  // ROUT1 音量: -20dB

    // 14. 关闭 Class-D (默认), 使用 AB 类输出
    {REG_CLASSD_CTRL_1, 0x0000},
    {REG_CLASSD_CTRL_2, 0x0000},
};

// -------- API --------

/// 打开 I2C 总线, 写入 WM8960 初始化序列
/// @param i2c_bus_path e.g. "/dev/i2c-1"
/// @return 0=成功, -1=打开失败, -2=写入失败
int wm8960_init(const std::string &i2c_bus_path = "/dev/i2c-1");

/// 向 WM8960 单个寄存器写入 9-bit 值
/// @param fd I2C 设备文件描述符
/// @param reg 寄存器地址 (7-bit)
/// @param value 9-bit 数据值
/// @return 0=成功, -1=失败
int wm8960_reg_write(int fd, uint8_t reg, uint16_t value);

/// 关闭 I2C 总线
void wm8960_deinit(int fd);

/// ALSA 回退配置: 通过 amixer 设置 WM8960 (内核驱动已绑定时用)
/// 无需 root, 无需 I2C 访问
void wm8960_configure_alsa();

#endif // RPIANC_WM8960_INIT_H
