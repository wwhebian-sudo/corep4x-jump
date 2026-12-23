// 轻量级抗锯齿 2D 渲染层 —— 分条带渲染到内部 SRAM，不依赖 LVGL
#pragma once
#include <stdint.h>
#include <math.h>
#include <algorithm>
#include "esp_lcd_types.h"

#define SCREEN_W 480
#define SCREEN_H 480
#define BAND_H   240          // 条带高度（480x240x2 = 230KB，放内部 SRAM；2 段推屏，省一半 DMA 启动开销）

struct V2 { float x, y; };

namespace gfx {

extern uint16_t *fb;          // 当前条带的像素缓冲（内部 SRAM），行号为 y - band_y0
extern int band_y0, band_y1;  // 当前条带覆盖的绝对 y 范围 [band_y0, band_y1)

void init(esp_lcd_panel_handle_t panel);
void set_bg(const uint16_t *full_bg);   // 注册全屏背景快照（PSRAM）
void begin_band(int y, int h);          // 铺该条带的背景
void end_band();                        // 把该条带推给面板
void flush(int x, int y, int w, int h);
void clear(uint16_t c);

// ---------- 颜色工具 ----------
static inline uint16_t rgb(int r, int g, int b) {
    if (r < 0) { r = 0; }
    if (r > 255) { r = 255; }
    if (g < 0) { g = 0; }
    if (g > 255) { g = 255; }
    if (b < 0) { b = 0; }
    if (b > 255) { b = 255; }
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static inline int r5(uint16_t c) { return ((c >> 11) & 0x1F) * 255 / 31; }
static inline int g6(uint16_t c) { return ((c >> 5) & 0x3F) * 255 / 63; }
static inline int b5(uint16_t c) { return (c & 0x1F) * 255 / 31; }

static inline uint16_t mix(uint16_t a, uint16_t b, float t) {
    int it = (int)(t * 256.f);
    if (it <= 0) return a;
    if (it >= 256) return b;
    int na = 256 - it;
    int ar = a >> 11, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    int br = b >> 11, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
    int r = (ar * na + br * it) >> 8;
    int g = (ag * na + bg * it) >> 8;
    int bl = (ab * na + bb * it) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}
static inline uint16_t shade(uint16_t c, float k) {   // k<1 变暗，k>1 变亮
    int f = (int)(k * 64.f);
    if (f < 0) f = 0;
    if (f > 128) f = 128;
    int r = ((c >> 11) * f) >> 6;
    int g = (((c >> 5) & 0x3F) * f) >> 6;
    int b = ((c & 0x1F) * f) >> 6;
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// ---------- 像素级 ----------
static inline bool in_band(int y) { return y >= band_y0 && y < band_y1; }

static inline void put(int x, int y, uint16_t c) {
    if ((unsigned)x >= SCREEN_W) return;
    if (!in_band(y)) return;
    fb[(y - band_y0) * SCREEN_W + x] = c;
}
static inline void blend(int x, int y, uint16_t c, float a) {
    if ((unsigned)x >= SCREEN_W) return;
    if (!in_band(y)) return;
    if (a <= 0.002f) return;
    uint16_t *p = &fb[(y - band_y0) * SCREEN_W + x];
    if (a >= 0.998f) { *p = c; return; }
    *p = mix(*p, c, a);
}

// ---------- 基本图元 ----------
void fill_rect(int x, int y, int w, int h, uint16_t c);
void fill_rect_blend(int x, int y, int w, int h, uint16_t c, float a);
void hspan_aa(float xL, float xR, int y, uint16_t c, float alpha = 1.0f);

// 菱形（等距方块顶面），带边缘抗锯齿
void diamond(float cx, float cy, float hw, float hh, uint16_t c, float alpha = 1.0f);

// 带垂直渐变的菱形：cFar 远端，cNear 近端
void diamond_grad(float cx, float cy, float hw, float hh, uint16_t cFar, uint16_t cNear);

// 任意凸四边形，带抗锯齿（用于方块侧面）
void quad_aa(const V2 p[4], uint16_t c, float alpha = 1.0f);

// 带垂直渐变的四边形：cTop 上沿，cBot 下沿
void quad_grad_aa(const V2 p[4], uint16_t cTop, uint16_t cBot);

// 椭圆 / 圆，带抗锯齿
void ellipse(float cx, float cy, float rx, float ry, uint16_t c, float alpha = 1.0f);
void circle(float cx, float cy, float r, uint16_t c, float alpha = 1.0f);

// 柔和阴影：椭圆径向衰减
void shadow_ellipse(float cx, float cy, float rx, float ry, uint16_t c, float strength);

// 圆头线段（字体、光轨）
void line_round(float x0, float y0, float x1, float y1, float w, uint16_t c, float alpha = 1.0f);

// 菱形描边（高光边）
void diamond_edge(float cx, float cy, float hw, float hh, uint16_t c, float alpha);

}  // namespace gfx
