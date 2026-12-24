#pragma once

// ============================================================
// ESP32-S3-Touch-AMOLED-2.16 引脚定义
// 来源：微雪官方示例 pin_config.h（已核对）
// ============================================================

#define XPOWERS_CHIP_AXP2101

// --- AMOLED 显示屏 (CO5300, QSPI) ---
#define LCD_SDIO0  4
#define LCD_SDIO1  5
#define LCD_SDIO2  6
#define LCD_SDIO3  7
#define LCD_SCLK   38
#define LCD_RESET  39
#define LCD_CS     12
#define LCD_WIDTH  480
#define LCD_HEIGHT 480

// --- 触摸 (CST9220) ---
#define IIC_SDA 15
#define IIC_SCL 14
#define TP_INT  11
#define TP_RST  40

// --- 用户按键 (Key3) ---
// 按下时接地，使用 INPUT_PULLUP。BOOT/PWR 保留原厂用途。
#define USER_KEY_PIN 18

// --- 音频 (ES7210 / ES8311) ---
#define PIN_ES7210_BCLK  9
#define PIN_ES7210_LRCK  45
#define PIN_ES7210_DIN   10
#define PIN_ES7210_MCLK  42
#define PIN_ES8311_DOUT  8
#define PA               46
