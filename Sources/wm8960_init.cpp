//
//  WM8960 HAT 初始化实现
//  通过 Linux I2C-dev 接口写入寄存器配置
//
//  接线: WM8960 HAT 直接插 RPi 4B GPIO,
//        I2C1 (SDA=GPIO2, SCL=GPIO3) 为默认总线
//

#include "../Headers/wm8960_init.h"

#include <cstring>
#include <cerrno>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>

int wm8960_reg_write(int fd, uint8_t reg, uint16_t value) {
    // WM8960 I2C 写协议: 3 字节
    // byte 0: 寄存器地址 (7-bit, MSB first)
    // byte 1: value[8:1] (高 8 位)
    // byte 2: value[0] 在 bit 7, bit[6:0] = 0
    uint8_t buf[3];
    buf[0] = reg;
    buf[1] = (value >> 1) & 0xFF;   // value[8:1]
    buf[2] = (value & 0x01) << 7;   // value[0] in bit 7

    struct i2c_msg msg;
    msg.addr  = WM8960_I2C_ADDR;
    msg.flags = 0;  // write
    msg.len   = 3;
    msg.buf   = buf;

    struct i2c_rdwr_ioctl_data data;
    data.msgs  = &msg;
    data.nmsgs = 1;

    if (ioctl(fd, I2C_RDWR, &data) < 0) {
        std::cerr << "[WM8960] I2C write failed (reg=0x" << std::hex
                  << (int)reg << ", val=0x" << value << std::dec
                  << "): " << strerror(errno) << std::endl;
        return -1;
    }

    return 0;
}

int wm8960_init(const std::string &i2c_bus_path) {
    int fd = open(i2c_bus_path.c_str(), O_RDWR);
    if (fd < 0) {
        std::cerr << "[WM8960] Can't open " << i2c_bus_path
                  << ": " << strerror(errno) << std::endl;
        std::cerr << "[WM8960] ALSA 可能已通过内核驱动管理 codec, 跳过 I2C 初始化." << std::endl;
        return -1;
    }

    // 跳过 I2C_SLAVE — 内核 ASoC 驱动已绑定时会返回 EBUSY.
    // I2C_RDWR 消息可携带地址, 不需要 slave attach.
    // 直接使用 I2C_RDWR 尝试写入.

    std::cout << "[WM8960] Writing init sequence (" << ANC_INIT_SEQUENCE.size()
              << " regs) to 0x" << std::hex << (int)WM8960_I2C_ADDR << std::dec << " ..."
              << std::endl;

    int errors = 0;
    for (const auto &cfg : ANC_INIT_SEQUENCE) {
        if (wm8960_reg_write(fd, cfg.reg, cfg.value) < 0) {
            errors++;
            // 第一次失败后停止 — 大概率所有后续都会失败
            break;
        }
    }

    if (errors > 0) {
        std::cerr << "[WM8960] I2C 写入失败 (内核驱动可能已占用 I2C 地址)." << std::endl;
        std::cerr << "[WM8960] 改用 ALSA amixer 配置 — 见 wm8960_configure_alsa()" << std::endl;
        close(fd);
        return -1;
    }

    std::cout << "[WM8960] Init OK." << std::endl;
    return fd;
}

// ALSA 回退: 通过 amixer 配置 WM8960 (无需 raw I2C)
// numid 来自 `amixer -c 2 controls` 输出
void wm8960_configure_alsa() {
    std::cout << "[WM8960] 通过 ALSA amixer 配置 (card 2)..." << std::endl;

    // 构建命令数组: 每行 "amixer -c 2 cset numid=N value(s)"
    // 大部分已有默认值, 显式设置确保 ANC 环境正确
    const char *cmds[] = {
        // ===== 关闭 ALC (自动电平控制) =====
        // ALC 会动态调整增益, 严重干扰 LMS 收敛
        "amixer -c 2 cset numid=26 0",   // ALC Function: Off (默认已 off, 显式确保)

        // ===== 关闭 3D 立体声增强 =====
        "amixer -c 2 cset numid=25 off", // 3D Switch: off

        // ===== 关闭噪声门 =====
        "amixer -c 2 cset numid=35 off", // Noise Gate Switch: off

        // ===== ADC 高通滤波器: off (我们用软件 DC removal) =====
        "amixer -c 2 cset numid=19 off", // ADC High Pass Filter Switch: off

        // ===== 降低麦克风输入增益, 防削波 =====
        // LINPUT1/RINPUT1 Volume: 之前是 3 (29dB), 减到 1 (13dB)
        "amixer -c 2 cset numid=9 1",    // Left Input Boost LINPUT1 Volume: 13dB
        "amixer -c 2 cset numid=8 1",    // Right Input Boost RINPUT1 Volume: 13dB

        // ===== 设定 ADC 录音音量 =====
        // 原值 195 ≈ 0dB, 保持不动
        // Capture Volume: 63 太大 (= 30dB), 减小防止 ADC 削波
        "amixer -c 2 cset numid=1 40",   // Capture Volume: 40/63 ≈ 12.75dB

        // ===== 耳机输出: 从静音调到可听水平 =====
        // Headphone Playback Volume 之前是 0 (静音)
        "amixer -c 2 cset numid=11 100,100", // HP Vol: 100/127 ≈ -21dB (安全起步)

        // ===== 扬声器输出音量 =====
        // Speaker Playback Volume 104/127 ≈ -17dB, 保持
        "amixer -c 2 cset numid=13 104,104",

        // ===== 确保 DAC → 输出路径使能 =====
        "amixer -c 2 cset numid=51 on",  // Left Output Mixer PCM Playback: on
        "amixer -c 2 cset numid=54 on",  // Right Output Mixer PCM Playback: on

        // ===== ADC 数据选择: 左=左ADC, 右=右ADC =====
        "amixer -c 2 cset numid=41 0",   // ADC Data Output Select: 默认

        // ===== DAC 非静音, 立体声 =====
        "amixer -c 2 cset numid=42 0",   // DAC Mono Mix: Stereo

        nullptr
    };

    int ok = 0, fail = 0;
    for (int i = 0; cmds[i] != nullptr; i++) {
        int rc = system(cmds[i]);
        if (rc == 0) ok++; else fail++;
    }
    std::cout << "[WM8960] ALSA 配置: " << ok << " OK, " << fail << " fail"
              << std::endl;
}

void wm8960_deinit(int fd) {
    if (fd >= 0) {
        close(fd);
        std::cout << "[WM8960] I2C bus closed." << std::endl;
    }
}
