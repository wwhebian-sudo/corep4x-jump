#include "board.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_st7102.h"
#include "esp_lcd_touch_cst3xx.h"
#include "M5IOE1.h"
#include "M5PM1.h"

static const char *TAG = "board";

// ---------------- 板上资源 ----------------
#define PIN_I2C_SDA 11
#define PIN_I2C_SCL 9

#define PIN_PYB_TP_RST M5IOE1_PIN_8
#define PIN_PYB_LCD_RST M5IOE1_PIN_11
#define PIN_PYB_LCD_BL M5IOE1_PIN_9
#define PIN_PYB_LCD_PWR M5IOE1_PIN_10
#define PIN_PYB_L3B_EN M5IOE1_PIN_12
#define PIN_PYB_AU_PWR M5IOE1_PIN_1
#define PIN_PYB_SPK_PWR M5IOE1_PIN_3

#define I2C_ADDR_PM1 0x6E
#define TP_INT_PIN 1

esp_lcd_panel_handle_t g_panel = nullptr;
esp_lcd_touch_handle_t g_touch = nullptr;

static M5IOE1 s_pyb;
static M5PM1 s_pm1;
static i2c_master_bus_handle_t s_bus = nullptr;
static esp_lcd_dsi_bus_handle_t s_dsi_bus = nullptr;
static esp_lcd_panel_io_handle_t s_dbi_io = nullptr;
static esp_ldo_channel_handle_t s_ldo = nullptr;

static esp_err_t lcd_hw_init() {
    esp_ldo_channel_config_t ldo_cfg = {};
    ldo_cfg.chan_id = 3;
    ldo_cfg.voltage_mv = 2500;
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &s_ldo), TAG, "ldo");

    esp_lcd_dsi_bus_config_t bus_cfg = {};
    bus_cfg.bus_id = 0;
    bus_cfg.num_data_lanes = 2;
    bus_cfg.lane_bit_rate_mbps = 700;
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &s_dsi_bus), TAG, "dsi bus");

    esp_lcd_dbi_io_config_t dbi_cfg = {
        .virtual_channel = 0,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi_bus, &dbi_cfg, &s_dbi_io), TAG, "dbi io");

    esp_lcd_dpi_panel_config_t dpi_cfg;
    memset(&dpi_cfg, 0, sizeof(dpi_cfg));
    dpi_cfg.virtual_channel = 0;
    dpi_cfg.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;
    dpi_cfg.dpi_clock_freq_mhz = 24;
    dpi_cfg.in_color_format = LCD_COLOR_FMT_RGB565;
    dpi_cfg.out_color_format = LCD_COLOR_FMT_RGB565;
    dpi_cfg.num_fbs = 2;
    dpi_cfg.video_timing.h_size = 480;
    dpi_cfg.video_timing.v_size = 480;
    dpi_cfg.video_timing.hsync_pulse_width = 2;
    dpi_cfg.video_timing.hsync_back_porch = 40;
    dpi_cfg.video_timing.hsync_front_porch = 40;
    dpi_cfg.video_timing.vsync_pulse_width = 4;
    dpi_cfg.video_timing.vsync_back_porch = 8;
    dpi_cfg.video_timing.vsync_front_porch = 200;

    st7102_vendor_config_t vendor = {};
    vendor.init_cmds = st7102_init_cmds;
    vendor.init_cmds_size = sizeof(st7102_init_cmds) / sizeof(st7102_init_cmds[0]);
    vendor.init_in_command_mode = false;
    vendor.mipi_config.dsi_bus = s_dsi_bus;
    vendor.mipi_config.dpi_config = &dpi_cfg;

    esp_lcd_panel_dev_config_t dev_cfg = {};
    dev_cfg.reset_gpio_num = GPIO_NUM_NC;
    dev_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    dev_cfg.bits_per_pixel = 16;
    dev_cfg.data_endian = LCD_RGB_DATA_ENDIAN_LITTLE;
    dev_cfg.vendor_config = &vendor;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7102(s_dbi_io, &dev_cfg, &g_panel), TAG, "panel");

    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(g_panel), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(g_panel), TAG, "panel init");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(g_panel, true), TAG, "panel on");
    return ESP_OK;
}

static esp_err_t touch_hw_init() {
    esp_lcd_panel_io_i2c_config_t io_cfg;
    memset(&io_cfg, 0, sizeof(io_cfg));
    io_cfg.dev_addr = ESP_LCD_TOUCH_IO_I2C_CST3XX_ADDRESS;
    io_cfg.control_phase_bytes = 1;
    io_cfg.dc_bit_offset = 0;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    io_cfg.flags.dc_low_on_data = 0;
    io_cfg.flags.disable_control_phase = 1;
    io_cfg.scl_speed_hz = 400000;

    esp_lcd_panel_io_handle_t tp_io = nullptr;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_bus, &io_cfg, &tp_io), TAG, "tp io");

    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = 480,
        .y_max = 480,
        .rst_gpio_num = (gpio_num_t)-1,
        .int_gpio_num = (gpio_num_t)TP_INT_PIN,
        .levels = {.reset = 0, .interrupt = 0},
        .flags = {.swap_xy = 0, .mirror_x = 1, .mirror_y = 1},
        .process_coordinates = nullptr,
        .interrupt_callback = nullptr,
        .user_data = nullptr,
        .driver_data = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_cst3xx(tp_io, &tp_cfg, &g_touch), TAG, "tp new");
    return ESP_OK;
}

void board_set_backlight(uint8_t percent) {
    if (percent > 100) percent = 100;
    s_pyb.setPwmFrequency(50000);
    s_pyb.setPwmDuty(0, percent, false, percent > 0);
    s_pyb.setDriveMode(PIN_PYB_LCD_BL, 0);
}

esp_err_t board_init() {
    // 1. I2C 总线
    i2c_master_bus_config_t i2c_cfg = {};
    i2c_cfg.i2c_port = I2C_NUM_0;
    i2c_cfg.sda_io_num = (gpio_num_t)PIN_I2C_SDA;
    i2c_cfg.scl_io_num = (gpio_num_t)PIN_I2C_SCL;
    i2c_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    i2c_cfg.glitch_ignore_cnt = 7;
    i2c_cfg.flags.enable_internal_pullup = true;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c_cfg, &s_bus), TAG, "i2c");

    // 2. M5IOE1 扩展 IO
    s_pyb.begin(s_bus, 0xFF, M5IOE1_I2C_FREQ_400K, M5IOE1_INT_MODE_POLLING);

    // 复位线先释放为高（开漏，避免反灌）
    s_pyb.pinMode(PIN_PYB_TP_RST, OUTPUT);
    s_pyb.setDriveMode(PIN_PYB_TP_RST, M5IOE1_DRIVE_OPENDRAIN);
    s_pyb.digitalWrite(PIN_PYB_TP_RST, HIGH);

    s_pyb.pinMode(PIN_PYB_LCD_RST, OUTPUT);
    s_pyb.setDriveMode(PIN_PYB_LCD_RST, M5IOE1_DRIVE_OPENDRAIN);
    s_pyb.digitalWrite(PIN_PYB_LCD_RST, HIGH);

    // 3. 外设主电源轨 L3B
    s_pyb.pinMode(PIN_PYB_L3B_EN, OUTPUT);
    s_pyb.digitalWrite(PIN_PYB_L3B_EN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(60));

    // 4. 电源管理
    s_pm1.begin(s_bus, I2C_ADDR_PM1, 100000);
    s_pm1.wdtSet(0);

    // 5. 屏幕供电 + 复位
    s_pyb.pinMode(PIN_PYB_LCD_PWR, OUTPUT);
    s_pyb.digitalWrite(PIN_PYB_LCD_PWR, HIGH);
    vTaskDelay(pdMS_TO_TICKS(30));

    s_pyb.digitalWrite(PIN_PYB_LCD_RST, LOW);
    vTaskDelay(pdMS_TO_TICKS(100));
    s_pyb.digitalWrite(PIN_PYB_LCD_RST, HIGH);
    vTaskDelay(pdMS_TO_TICKS(120));

    ESP_LOGI(TAG, "LCD hw init");
    esp_err_t ret = lcd_hw_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "lcd init failed: %s", esp_err_to_name(ret));
        return ret;
    }
    board_set_backlight(90);

    // 6. 触摸
    s_pyb.digitalWrite(PIN_PYB_TP_RST, LOW);
    vTaskDelay(pdMS_TO_TICKS(100));
    s_pyb.digitalWrite(PIN_PYB_TP_RST, HIGH);
    vTaskDelay(pdMS_TO_TICKS(60));

    ret = touch_hw_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "touch init failed: %s", esp_err_to_name(ret));
        // 触摸失败也继续跑，方便定位问题
    }
    ESP_LOGI(TAG, "board ready");
    return ESP_OK;
}

bool board_touch_read(uint16_t *x, uint16_t *y, bool *pressed) {
    *pressed = false;
    if (!g_touch) return false;
    if (esp_lcd_touch_read_data(g_touch) != ESP_OK) return false;
    uint16_t xs[5], ys[5];
    uint8_t cnt = 0;
    bool ok = esp_lcd_touch_get_coordinates(g_touch, xs, ys, nullptr, &cnt, 5);
    if (ok && cnt > 0) {
        // 屏幕整体 180° 旋转后，触摸坐标同步翻转
        *x = (uint16_t)(479 - xs[0]);
        *y = (uint16_t)(479 - ys[0]);
        *pressed = true;
        return true;
    }
    return false;
}

i2c_master_bus_handle_t board_i2c_bus() { return s_bus; }

void board_audio_power(bool on) {
    s_pyb.pinMode(PIN_PYB_AU_PWR, OUTPUT);
    s_pyb.digitalWrite(PIN_PYB_AU_PWR, on ? HIGH : LOW);
    vTaskDelay(pdMS_TO_TICKS(5));
    int lv = s_pyb.digitalRead(PIN_PYB_AU_PWR);
    int lcd = s_pyb.digitalRead(PIN_PYB_LCD_PWR);   // 对照：这个脚确定是拉高的
    ESP_LOGI(TAG, "AU_PWR_EN set=%d read=%d (lcd_pwr read=%d)", on ? 1 : 0, lv, lcd);
    if (on) vTaskDelay(pdMS_TO_TICKS(20));
}

void board_audio_pa(bool on) {
    s_pyb.pinMode(PIN_PYB_SPK_PWR, OUTPUT);
    s_pyb.digitalWrite(PIN_PYB_SPK_PWR, on ? HIGH : LOW);
    vTaskDelay(pdMS_TO_TICKS(5));
    int lv = s_pyb.digitalRead(PIN_PYB_SPK_PWR);
    ESP_LOGI(TAG, "SPK_PWR_EN set=%d read=%d", on ? 1 : 0, lv);
}
