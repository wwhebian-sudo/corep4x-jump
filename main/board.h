#pragma once
#include "esp_err.h"
#include "esp_lcd_types.h"
#include "esp_lcd_touch.h"
#include "driver/i2c_master.h"

extern esp_lcd_panel_handle_t g_panel;
extern esp_lcd_touch_handle_t g_touch;

esp_err_t board_init();
void board_set_backlight(uint8_t percent);

// 读取触摸：返回 true 表示有坐标，*pressed 表示手指是否在屏上
bool board_touch_read(uint16_t *x, uint16_t *y, bool *pressed);

// 内部 I2C 总线句柄（ES8311 等外设共用）
i2c_master_bus_handle_t board_i2c_bus();

// 音频功放 + 喇叭供电
void board_audio_power(bool on);
void board_audio_pa(bool on);
