// ES8311 + I2S 实时软件混音器
// 14 个发声槽并行叠加，波形为查表正弦 / 方波 / 锯齿 / 白噪，支持扫频与包络
#include "audio.h"
#include "board.h"

#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/i2s_std.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "audio";

// 板上音频引脚（注意：数据线硬件走线是交叉的，播放必须走 GPIO3）
#define PIN_I2S_MCLK 2
#define PIN_I2S_BCLK 6
#define PIN_I2S_WS   4
#define PIN_I2S_DOUT 3

#define ES8311_ADDR 0x18

#define SAMPLE_RATE 16000
#define MCLK_HZ     (SAMPLE_RATE * 256)
#define CHUNK       256
#define MAXV        14

static i2s_chan_handle_t s_tx = nullptr;
static i2c_master_dev_handle_t s_codec = nullptr;
static bool s_ok = false;
static volatile bool s_hush = false;

// ------------------------------------------------------------------ 波形表
static float s_sin[256];

struct Voice {
    uint8_t  on;
    uint8_t  wave;      // 0 正弦 1 方波 2 锯齿 3 白噪
    float    amp;
    int      total, t, delay;
    uint32_t ph, inc;
    int32_t  incd;
    uint32_t lfsr;
};

static Voice s_v[MAXV];

static void build_tables() {
    for (int i = 0; i < 256; i++) {
        s_sin[i] = sinf((float)i * (6.283185307f / 256.f));
    }
}

// 分配一个发声槽：频率 f0 -> f1 线性扫描，时长 ms 毫秒，延迟 dms 毫秒
static void spawn(int wave, float f0, float f1, int ms, float amp, int dms) {
    int slot = -1;
    for (int i = 0; i < MAXV; i++) {
        if (!s_v[i].on) { slot = i; break; }
    }
    if (slot < 0) {
        // 全忙：抢占剩余时间最短的
        int best = 0, bl = 1 << 30;
        for (int i = 0; i < MAXV; i++) {
            int left = s_v[i].total - s_v[i].t;
            if (left < bl) { bl = left; best = i; }
        }
        slot = best;
    }
    Voice &v = s_v[slot];
    int dly = SAMPLE_RATE * dms / 1000;
    int body = SAMPLE_RATE * ms / 1000;
    v.on = 1;
    v.wave = (uint8_t)wave;
    v.amp = amp;
    v.delay = dly;
    v.total = body + dly;
    v.t = 0;
    v.ph = 0;
    v.lfsr = 0x1234567u + (uint32_t)(slot * 2654435761u);
    const float K = 4294967296.f / (float)SAMPLE_RATE;
    v.inc = (uint32_t)(int32_t)(f0 * K);
    v.incd = (int32_t)((f1 - f0) * K / (float)(body > 0 ? body : 1));
}

// ------------------------------------------------------------------ ES8311
static bool es_write(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_codec, buf, 2, 100) == ESP_OK;
}

static bool es_read(uint8_t reg, uint8_t *val) {
    return i2c_master_transmit_receive(s_codec, &reg, 1, val, 1, 100) == ESP_OK;
}

static bool es_update(uint8_t reg, uint8_t mask, uint8_t val) {
    uint8_t v = 0;
    if (!es_read(reg, &v)) return false;
    v = (uint8_t)((v & mask) | val);
    return es_write(reg, v);
}

static bool es8311_init(void) {
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = ES8311_ADDR;
    cfg.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(board_i2c_bus(), &cfg, &s_codec) != ESP_OK) {
        ESP_LOGE(TAG, "add codec device");
        return false;
    }

    uint8_t id = 0;
    if (!es_read(0xFD, &id)) {
        ESP_LOGE(TAG, "codec not responding");
        return false;
    }
    ESP_LOGI(TAG, "ES8311 chip id 0x%02X", id);

    // 照抄 esp_codec_dev 的 es8311 上电序列
    es_write(0x0D, 0xFA);
    es_write(0x44, 0x08);
    es_write(0x44, 0x08);
    es_write(0x01, 0x30);
    es_write(0x02, 0x00);
    es_write(0x03, 0x10);
    es_write(0x16, 0x24);
    es_write(0x04, 0x10);
    es_write(0x05, 0x00);
    es_write(0x0B, 0x00);
    es_write(0x0C, 0x00);
    es_write(0x10, 0x1F);
    es_write(0x11, 0x7F);
    es_write(0x00, 0x80);
    es_update(0x00, 0xBF, 0x00);
    es_write(0x01, 0x3F);
    es_update(0x06, 0xDF, 0x00);
    es_write(0x13, 0x10);
    es_write(0x1B, 0x0A);
    es_write(0x1C, 0x6A);
    es_write(0x44, 0x58);                  // DAC 内部参考信号，无声的关键

    es_write(0x09, 0x10);
    es_write(0x0A, 0x10);
    es_update(0x02, 0x07, 0x00);
    es_write(0x05, 0x00);
    es_write(0x03, 0x10);
    es_write(0x04, 0x20);
    es_update(0x07, 0xC0, 0x00);
    es_write(0x08, 0xFF);
    es_update(0x06, 0xE0, 0x03);

    es_write(0x00, 0x80);
    es_update(0x00, 0xBF, 0x00);
    es_write(0x01, 0x3F);
    es_update(0x09, 0xBF, 0x00);
    es_update(0x0A, 0xBF, 0x00);
    es_write(0x17, 0xBF);
    es_write(0x0E, 0x02);
    es_write(0x12, 0x00);
    es_write(0x14, 0x1A);
    es_update(0x14, 0xBF, 0x00);
    es_write(0x0D, 0x01);
    es_write(0x15, 0x40);
    es_write(0x37, 0x08);
    es_write(0x45, 0x00);

    es_update(0x31, 0x9F, 0x00);           // 解除 DAC 静音
    es_write(0x32, 0xBF);                  // 约 0dB

    const uint8_t chk[] = {0x00, 0x01, 0x09, 0x0A, 0x12, 0x13, 0x31, 0x32, 0x44};
    for (size_t i = 0; i < sizeof(chk); i++) {
        uint8_t v = 0;
        if (es_read(chk[i], &v)) ESP_LOGI(TAG, "reg %02X = %02X", chk[i], v);
        else ESP_LOGE(TAG, "reg %02X read fail", chk[i]);
    }
    return true;
}

// ------------------------------------------------------------------ 混音
static void fill_buffer(int32_t *out, int n) {
    for (int i = 0; i < n; i++) {
        float acc = 0.f;
        for (int k = 0; k < MAXV; k++) {
            Voice &v = s_v[k];
            if (!v.on) continue;
            if (v.delay > 0) { v.delay--; v.t++; continue; }

            int left = v.total - v.t;
            if (left <= 0) { v.on = 0; continue; }
            // 包络：起音 2ms 线性 + 二次衰减
            float e = (float)left / (float)v.total;
            e *= e;
            if (v.t < 32) e *= (float)v.t * (1.f / 32.f);

            float s;
            if (v.wave == 0) {
                s = s_sin[v.ph >> 24];
            } else if (v.wave == 1) {
                s = (v.ph & 0x80000000u) ? 0.72f : -0.72f;
            } else if (v.wave == 2) {
                s = (float)((int32_t)v.ph >> 9) * (1.f / 4194304.f);
            } else {
                v.lfsr = v.lfsr * 1664525u + 1013904223u;
                s = (float)((int32_t)(v.lfsr >> 9)) * (1.f / 4194304.f);
                s *= s > 0.f ? 1.f : 0.85f;
            }
            acc += s * e * v.amp;

            v.ph += v.inc;
            v.inc = (uint32_t)((int32_t)v.inc + v.incd);
            v.t++;
        }
        // 一阶低通：削掉刺耳的高频，音色更"厚"（fc≈4.8kHz @16kHz）
        static float lp = 0.f;
        lp += (acc - lp) * 0.85f;
        // 软限幅：爆音叠加时不炸喇叭
        float y = lp / (1.f + fabsf(lp) * 0.30f);
        if (s_hush) y = 0.f;
        int32_t smp = (int32_t)(y * 1150000000.f);
        out[i * 2] = smp;
        out[i * 2 + 1] = smp;
    }
}

// ------------------------------------------------------------------ 音色
static void play_def(int id) {
    switch (id) {
        case SFX_GUN:
            // 机械「咔」：短气声 + 方波主体下滑 + 低频冲击（全部限制在 8k 以内）
            spawn(3, 4200.f, 1700.f, 9, 0.060f, 0);
            spawn(1, 980.f, 360.f, 24, 0.105f, 0);
            spawn(2, 1600.f, 520.f, 17, 0.055f, 1);
            spawn(0, 185.f, 92.f, 28, 0.085f, 0);
            break;
        case SFX_LASER:
            // 持续「滋——」：锯齿主音 + 高八度错拍 + 轻微气流，连发时叠成连续光带
            spawn(2, 1720.f, 1400.f, 56, 0.085f, 0);
            spawn(1, 3440.f, 2760.f, 48, 0.032f, 0);
            spawn(3, 5200.f, 3800.f, 44, 0.020f, 0);
            break;
        case SFX_PLASMA:
            spawn(0, 380.f, 1480.f, 82, 0.14f, 0);
            spawn(0, 760.f, 2960.f, 58, 0.045f, 0);
            spawn(3, 2200.f, 3600.f, 36, 0.035f, 0);
            break;
        case SFX_MISSILE:
            spawn(3, 2800.f, 520.f, 130, 0.10f, 0);
            spawn(2, 200.f, 540.f, 120, 0.06f, 0);
            break;
        case SFX_HIT:
            spawn(3, 6000.f, 2900.f, 12, 0.070f, 0);
            spawn(1, 1600.f, 1050.f, 15, 0.045f, 0);
            break;
        case SFX_EXP_S:
            // 低频「砰」压住重心，中频碎裂做质感，尾巴稍微拖一点烟
            spawn(0, 168.f, 46.f, 175, 0.235f, 0);
            spawn(0, 320.f, 120.f, 90, 0.075f, 0);
            spawn(3, 2600.f, 640.f, 105, 0.135f, 0);
            spawn(2, 760.f, 190.f, 92, 0.075f, 6);
            spawn(3, 1300.f, 420.f, 240, 0.038f, 26);
            break;
        case SFX_EXP_M:
            spawn(0, 132.f, 32.f, 300, 0.265f, 0);
            spawn(0, 250.f, 88.f, 130, 0.095f, 28);
            spawn(3, 2200.f, 380.f, 210, 0.165f, 0);
            spawn(3, 4800.f, 1500.f, 56, 0.075f, 0);
            spawn(2, 620.f, 150.f, 160, 0.070f, 12);
            spawn(3, 1100.f, 300.f, 380, 0.042f, 55);
            break;
        case SFX_EXP_L:
            spawn(3, 1800.f, 130.f, 430, 0.24f, 0);
            spawn(3, 5400.f, 900.f, 78, 0.14f, 0);
            spawn(0, 92.f, 28.f, 560, 0.24f, 0);
            spawn(3, 900.f, 120.f, 520, 0.11f, 120);
            break;
        case SFX_PICKUP:
            spawn(0, 760.f, 1520.f, 90, 0.13f, 0);
            spawn(0, 1140.f, 2280.f, 70, 0.05f, 0);
            break;
        case SFX_POWER:
            // 三连上行，像街机的「升武器」
            spawn(0, 700.f, 1400.f, 62, 0.14f, 0);
            spawn(0, 1050.f, 2100.f, 70, 0.10f, 55);
            spawn(0, 1400.f, 2800.f, 110, 0.10f, 110);
            break;
        case SFX_COIN:
            spawn(0, 1480.f, 1540.f, 45, 0.13f, 0);
            spawn(0, 2220.f, 2300.f, 80, 0.12f, 55);
            break;
        case SFX_BOMB:
            spawn(0, 70.f, 22.f, 900, 0.26f, 0);
            spawn(3, 1600.f, 60.f, 820, 0.24f, 0);
            spawn(3, 6200.f, 3200.f, 58, 0.12f, 0);
            spawn(0, 260.f, 88.f, 300, 0.10f, 30);
            break;
        case SFX_ALERT:
            for (int k = 0; k < 3; k++) {
                spawn(1, 660.f, 660.f, 95, 0.15f, 170 * k);
                spawn(0, 330.f, 330.f, 95, 0.09f, 170 * k);
            }
            break;
        case SFX_HURT:
            spawn(2, 380.f, 60.f, 320, 0.20f, 0);
            spawn(3, 1400.f, 150.f, 200, 0.14f, 0);
            break;
        case SFX_SPREAD:
            // 霰弹「噗」：宽噪声 + 下滑方波
            spawn(3, 5200.f, 1600.f, 26, 0.085f, 0);
            spawn(1, 320.f, 180.f, 42, 0.070f, 0);
            spawn(2, 900.f, 420.f, 22, 0.040f, 3);
            break;
        case SFX_HOMING:
            // 追踪弹「啾」：窄带高频上行
            spawn(0, 900.f, 2400.f, 46, 0.075f, 0);
            spawn(0, 1800.f, 3600.f, 26, 0.030f, 12);
            spawn(3, 4200.f, 6000.f, 18, 0.028f, 0);
            break;
        case SFX_ARC:
            // 电弧「啪」：宽频爆裂 + 极短低频
            spawn(3, 7000.f, 3000.f, 20, 0.105f, 0);
            spawn(3, 6000.f, 2400.f, 34, 0.055f, 6);
            spawn(0, 260.f, 120.f, 26, 0.045f, 0);
            break;
        case SFX_OVER:
            spawn(0, 560.f, 120.f, 700, 0.18f, 0);
            spawn(2, 260.f, 60.f, 700, 0.08f, 0);
            break;
        default:
            break;
    }
}

// ------------------------------------------------------------------ 节流
static int64_t s_last[SFX_COUNT];

static int gap_us(int id) {
    switch (id) {
        case SFX_GUN:     return 24000;
        case SFX_LASER:   return 40000;
        case SFX_HIT:     return 20000;
        case SFX_EXP_S:   return 32000;
        case SFX_PLASMA:  return 55000;
        case SFX_SPREAD:  return 45000;
        case SFX_HOMING:  return 60000;
        case SFX_ARC:     return 55000;
        default:          return 0;
    }
}

void audio_play(int id) {
    if (!s_ok || id < 0 || id >= SFX_COUNT) return;
    int64_t now = esp_timer_get_time();
    int g = gap_us(id);
    if (g && now - s_last[id] < g) return;
    s_last[id] = now;
    play_def(id);
}

void audio_hush() {
    s_hush = true;
    for (int i = 0; i < MAXV; i++) s_v[i].on = 0;
    s_hush = false;
}

// ------------------------------------------------------------------ 任务
static void audio_task(void *) {
    static int32_t s_buf[CHUNK * 2];
    while (true) {
        fill_buffer(s_buf, CHUNK);
        size_t written = 0;
        i2s_channel_write(s_tx, s_buf, sizeof(s_buf), &written, 200);
    }
}

bool audio_init() {
    build_tables();
    memset(s_v, 0, sizeof(s_v));
    memset(s_last, 0, sizeof(s_last));

    board_audio_power(true);

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    if (i2s_new_channel(&chan_cfg, &s_tx, nullptr) != ESP_OK) {
        ESP_LOGE(TAG, "i2s channel");
        return false;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE);
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                          I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = (gpio_num_t)PIN_I2S_MCLK;
    std_cfg.gpio_cfg.bclk = (gpio_num_t)PIN_I2S_BCLK;
    std_cfg.gpio_cfg.ws = (gpio_num_t)PIN_I2S_WS;
    std_cfg.gpio_cfg.dout = (gpio_num_t)PIN_I2S_DOUT;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    if (i2s_channel_init_std_mode(s_tx, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "i2s std");
        return false;
    }
    if (i2s_channel_enable(s_tx) != ESP_OK) {
        ESP_LOGE(TAG, "i2s enable");
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30));

    if (!es8311_init()) return false;

    vTaskDelay(pdMS_TO_TICKS(150));
    board_audio_pa(true);
    vTaskDelay(pdMS_TO_TICKS(300));

    s_ok = true;
    xTaskCreatePinnedToCore(audio_task, "audio", 4096, nullptr, 3, nullptr, 1);
    ESP_LOGI(TAG, "mixer ready, %d voices, mclk=%d", MAXV, MCLK_HZ);

    // 开机自检：两声短鸣，能听到就说明链路通了
    spawn(0, 990.f, 990.f, 90, 0.18f, 0);
    spawn(0, 1480.f, 1480.f, 130, 0.18f, 140);
    return true;
}

bool audio_ok() { return s_ok; }

void audio_note(float hz, int ms, float amp, int wave) {
    if (!s_ok) return;
    if (hz < 30.f) return;
    spawn(wave, hz, hz, ms, amp, 0);
}
