#include "gfx.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include <string.h>
#include <stdio.h>

namespace gfx {

uint16_t *fb = nullptr;
int band_y0 = 0, band_y1 = SCREEN_H;
static esp_lcd_panel_handle_t s_panel = nullptr;
static const uint16_t *s_bg = nullptr;

void init(esp_lcd_panel_handle_t panel) {
    s_panel = panel;
    // 条带缓冲必须放内部 SRAM：像素随机访问再也不走 PSRAM
    fb = (uint16_t *)heap_caps_malloc(SCREEN_W * BAND_H * sizeof(uint16_t),
                                      MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!fb) {
        printf("gfx: internal SRAM alloc failed (%d bytes), falls back to PSRAM\n",
               SCREEN_W * BAND_H * (int)sizeof(uint16_t));
        fb = (uint16_t *)heap_caps_malloc(SCREEN_W * BAND_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    } else {
        printf("gfx: band buffer in internal SRAM (%d bytes)\n", SCREEN_W * BAND_H * (int)sizeof(uint16_t));
    }
    if (fb) memset(fb, 0, SCREEN_W * BAND_H * sizeof(uint16_t));
}

void set_bg(const uint16_t *full_bg) { s_bg = full_bg; }

void begin_band(int y, int h) {
    if (y < 0) { h += y; y = 0; }
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (h <= 0) h = 1;
    band_y0 = y;
    band_y1 = y + h;
    if (!fb) return;
    if (s_bg) {
        memcpy(fb, s_bg + y * SCREEN_W, (size_t)h * SCREEN_W * sizeof(uint16_t));
    } else {
        memset(fb, 0, (size_t)h * SCREEN_W * sizeof(uint16_t));
    }
}

// 面板不支持 mirror，整屏 180° 旋转改为推屏前把条带缓冲整体倒序
// （一维倒序等价于二维 180° 旋转），再把条带落到上下镜像后的目标位置
void end_band() {
    if (!s_panel || !fb) return;
    int h = band_y1 - band_y0;
    // 64 位批量倒序：每次搬 4 个像素，比逐像素换位快约 3 倍
    int n4 = (h * SCREEN_W) / 4;
    uint32_t *p4 = (uint32_t *)fb;
    for (int i = 0, j = n4 - 1; i < j; i++, j--) {
        uint32_t t0 = p4[i * 2], t1 = p4[i * 2 + 1];
        p4[i * 2] = p4[j * 2 + 1]; p4[i * 2 + 1] = p4[j * 2];
        p4[j * 2] = t1; p4[j * 2 + 1] = t0;
    }
    int dy0 = SCREEN_H - band_y1;
    esp_lcd_panel_draw_bitmap(s_panel, 0, dy0, SCREEN_W, dy0 + h, fb);
}

void flush(int x, int y, int w, int h) {
    if (!s_panel || !fb) return;
    if (y < band_y0) { h -= (band_y0 - y); y = band_y0; }
    if (y + h > band_y1) h = band_y1 - y;
    if (h <= 0) return;
    esp_lcd_panel_draw_bitmap(s_panel, x, y, x + w, y + h, fb + (y - band_y0) * SCREEN_W + x);
}

void clear(uint16_t c) {
    if (!fb) return;
    int n = (band_y1 - band_y0) * SCREEN_W;
    for (int i = 0; i < n; i++) fb[i] = c;
}

// ------------------------------------------------------------------ 横线
void hspan_aa(float xL, float xR, int y, uint16_t c, float alpha) {
    if (!in_band(y)) return;
    if (xL > xR) { float t = xL; xL = xR; xR = t; }
    if (xR <= 0 || xL >= SCREEN_W) return;

    int x0 = (int)floorf(xL);
    int x1 = (int)ceilf(xR) - 1;
    if (x1 < x0) x1 = x0;

    if (x0 == x1) {
        float cov = xR - xL;
        if (cov > 1.f) cov = 1.f;
        blend(x0, y, c, cov * alpha);
        return;
    }
    // 左边缘
    float lc = (float)(x0 + 1) - xL;
    if (lc > 1.f) lc = 1.f;
    blend(x0, y, c, lc * alpha);
    // 中间满覆盖
    int a = x0 + 1 < 0 ? 0 : x0 + 1;
    int b = x1 - 1 >= SCREEN_W ? SCREEN_W - 1 : x1 - 1;
    uint16_t *row = &fb[(y - band_y0) * SCREEN_W];
    if (alpha >= 0.998f) {
        for (int x = a; x <= b; x++) row[x] = c;
    } else {
        for (int x = a; x <= b; x++) row[x] = mix(row[x], c, alpha);
    }
    // 右边缘
    float rc = xR - (float)x1;
    if (rc > 1.f) rc = 1.f;
    blend(x1, y, c, rc * alpha);
}

// ------------------------------------------------------------------ 矩形
void fill_rect(int x, int y, int w, int h, uint16_t c) {
    int x0 = std::max(0, x), x1 = std::min(SCREEN_W, x + w);
    int y0 = std::max(band_y0, y), y1 = std::min(band_y1, y + h);
    for (int yy = y0; yy < y1; yy++) {
        uint16_t *row = &fb[(yy - band_y0) * SCREEN_W];
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void fill_rect_blend(int x, int y, int w, int h, uint16_t c, float a) {
    int x0 = std::max(0, x), x1 = std::min(SCREEN_W, x + w);
    int y0 = std::max(band_y0, y), y1 = std::min(band_y1, y + h);
    for (int yy = y0; yy < y1; yy++) {
        uint16_t *row = &fb[(yy - band_y0) * SCREEN_W];
        for (int xx = x0; xx < x1; xx++) row[xx] = mix(row[xx], c, a);
    }
}

// 带垂直渐变的菱形顶面：cFar 给远端，cNear 给近端
void diamond_grad(float cx, float cy, float hw, float hh, uint16_t cFar, uint16_t cNear) {
    if (hh <= 0 || hw <= 0) return;
    int y0 = (int)floorf(cy - hh);
    int y1 = (int)ceilf(cy + hh);
    if (y1 < band_y0 || y0 >= band_y1) return;
    y0 = std::max(y0, band_y0);
    y1 = std::min(y1, band_y1 - 1);
    float inv = 1.f / (2.f * hh);
    for (int y = y0; y <= y1; y++) {
        float dy = (y + 0.5f) - cy;
        float t = fabsf(dy) / hh;
        if (t >= 1.f) continue;
        float u = (dy + hh) * inv;
        uint16_t c = mix(cFar, cNear, u);
        float dx = hw * (1.f - t);
        hspan_aa(cx - dx, cx + dx, y, c, 1.f);
    }
}

// 带垂直渐变的四边形（方块侧面）：cTop 给上沿，cBot 给下沿
void quad_grad_aa(const V2 p[4], uint16_t cTop, uint16_t cBot) {
    float ymin = p[0].y, ymax = p[0].y;
    for (int i = 1; i < 4; i++) {
        ymin = std::min(ymin, p[i].y);
        ymax = std::max(ymax, p[i].y);
    }
    int y0 = (int)floorf(ymin), y1 = (int)ceilf(ymax);
    if (y1 < band_y0 || y0 >= band_y1) return;
    y0 = std::max(y0, band_y0);
    y1 = std::min(y1, band_y1 - 1);
    float span = ymax - ymin;
    if (span < 0.001f) span = 1.f;
    float xs[4];
    for (int y = y0; y <= y1; y++) {
        float sy = y + 0.5f;
        int n = 0;
        for (int i = 0; i < 4; i++) {
            const V2 &a = p[i], &b = p[(i + 1) & 3];
            if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy)) {
                float t = (sy - a.y) / (b.y - a.y);
                if (n < 4) xs[n++] = a.x + (b.x - a.x) * t;
            }
        }
        if (n < 2) continue;
        float lo = xs[0], hi = xs[0];
        for (int i = 1; i < n; i++) {
            lo = std::min(lo, xs[i]);
            hi = std::max(hi, xs[i]);
        }
        uint16_t c = mix(cTop, cBot, (sy - ymin) / span);
        hspan_aa(lo, hi, y, c, 1.f);
    }
}

// ------------------------------------------------------------------ 菱形
void diamond(float cx, float cy, float hw, float hh, uint16_t c, float alpha) {
    if (hh <= 0 || hw <= 0) return;
    int y0 = (int)floorf(cy - hh);
    int y1 = (int)ceilf(cy + hh);
    if (y1 < band_y0 || y0 >= band_y1) return;
    y0 = std::max(y0, band_y0);
    y1 = std::min(y1, band_y1 - 1);
    for (int y = y0; y <= y1; y++) {
        float t = fabsf((y + 0.5f) - cy) / hh;
        if (t >= 1.f) continue;
        float dx = hw * (1.f - t);
        hspan_aa(cx - dx, cx + dx, y, c, alpha);
    }
}

void quad_aa(const V2 p[4], uint16_t c, float alpha) {    float ymin = p[0].y, ymax = p[0].y;    for (int i = 1; i < 4; i++) {
        ymin = std::min(ymin, p[i].y);
        ymax = std::max(ymax, p[i].y);
    }
    int y0 = (int)floorf(ymin), y1 = (int)ceilf(ymax);
    if (y1 < band_y0 || y0 >= band_y1) return;
    y0 = std::max(y0, band_y0);
    y1 = std::min(y1, band_y1 - 1);
    float xs[4];
    for (int y = y0; y <= y1; y++) {
        float sy = y + 0.5f;
        int n = 0;
        for (int i = 0; i < 4; i++) {
            const V2 &a = p[i], &b = p[(i + 1) & 3];
            if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy)) {
                float t = (sy - a.y) / (b.y - a.y);
                if (n < 4) xs[n++] = a.x + (b.x - a.x) * t;
            }
        }
        if (n >= 2) {
            float lo = xs[0], hi = xs[0];
            for (int i = 1; i < n; i++) {
                lo = std::min(lo, xs[i]);
                hi = std::max(hi, xs[i]);
            }
            hspan_aa(lo, hi, y, c, alpha);
        }
    }
}

// ------------------------------------------------------------------ 椭圆
void ellipse(float cx, float cy, float rx, float ry, uint16_t c, float alpha) {
    if (rx <= 0 || ry <= 0) return;
    int y0 = (int)floorf(cy - ry);
    int y1 = (int)ceilf(cy + ry);
    if (y1 < band_y0 || y0 >= band_y1) return;
    y0 = std::max(y0, band_y0);
    y1 = std::min(y1, band_y1 - 1);
    for (int y = y0; y <= y1; y++) {
        float t = ((y + 0.5f) - cy) / ry;
        if (t <= -1.f || t >= 1.f) continue;
        float dx = rx * sqrtf(1.f - t * t);
        hspan_aa(cx - dx, cx + dx, y, c, alpha);
    }
}

void circle(float cx, float cy, float r, uint16_t c, float alpha) {
    ellipse(cx, cy, r, r, c, alpha);
}

void shadow_ellipse(float cx, float cy, float rx, float ry, uint16_t c, float strength) {
    if (rx <= 0 || ry <= 0) return;
    int y0 = (int)floorf(cy - ry), y1 = (int)ceilf(cy + ry);
    if (y1 < band_y0 || y0 >= band_y1) return;
    int x0 = (int)floorf(cx - rx), x1 = (int)ceilf(cx + rx);
    y0 = std::max(y0, band_y0);
    y1 = std::min(y1, band_y1 - 1);
    for (int y = y0; y <= y1; y++) {
        float ny = ((y + 0.5f) - cy) / ry;
        uint16_t *row = &fb[(y - band_y0) * SCREEN_W];
        for (int x = x0; x <= x1; x++) {
            if ((unsigned)x >= SCREEN_W) continue;
            float nx = ((x + 0.5f) - cx) / rx;
            float d = nx * nx + ny * ny;
            if (d >= 1.f) continue;
            float a = strength * (1.f - d) * (1.f - d);
            row[x] = mix(row[x], c, a);
        }
    }
}

// ------------------------------------------------------------------ 圆头线
void line_round(float x0, float y0, float x1, float y1, float w, uint16_t c, float alpha) {
    float half = w * 0.5f;
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 0.0001f) {
        circle(x0, y0, half, c, alpha);
        return;
    }

    int iy0 = (int)floorf(std::min(y0, y1) - half - 1.f);
    int iy1 = (int)ceilf(std::max(y0, y1) + half + 1.f);
    if (iy1 < band_y0 || iy0 >= band_y1) return;
    iy0 = std::max(iy0, band_y0);
    iy1 = std::min(iy1, band_y1 - 1);

    for (int y = iy0; y <= iy1; y++) {
        float py = y + 0.5f;
        // 只扫这一行被线体覆盖的 x 窄带
        float tA = 0.f, tB = 1.f;
        if (fabsf(dy) > 0.001f) {
            float t1 = (py - half - 1.5f - y0) / dy;
            float t2 = (py + half + 1.5f - y0) / dy;
            tA = fminf(t1, t2);
            tB = fmaxf(t1, t2);
        }
        if (tB < 0.f || tA > 1.f) continue;
        tA = fmaxf(tA, 0.f);
        tB = fminf(tB, 1.f);
        float xa = x0 + dx * tA, xb = x0 + dx * tB;
        int ix0 = std::max(0, (int)floorf(fminf(xa, xb) - half - 1.5f));
        int ix1 = std::min(SCREEN_W - 1, (int)ceilf(fmaxf(xa, xb) + half + 1.5f));
        if (ix1 < ix0) continue;

        uint16_t *row = &fb[(y - band_y0) * SCREEN_W];
        for (int x = ix0; x <= ix1; x++) {
            float px = x + 0.5f;
            float t = ((px - x0) * dx + (py - y0) * dy) / len2;
            t = t < 0 ? 0 : (t > 1 ? 1 : t);
            float qx = px - (x0 + dx * t);
            float qy = py - (y0 + dy * t);
            float d = sqrtf(qx * qx + qy * qy);
            float cov = (half + 0.5f) - d;
            if (cov <= 0) continue;
            if (cov > 1.f) cov = 1.f;
            row[x] = mix(row[x], c, cov * alpha);
        }
    }
}

void diamond_edge(float cx, float cy, float hw, float hh, uint16_t c, float alpha) {
    V2 p[4] = {{cx, cy - hh}, {cx + hw, cy}, {cx, cy + hh}, {cx - hw, cy}};
    for (int i = 0; i < 4; i++) {
        line_round(p[i].x, p[i].y, p[(i + 1) & 3].x, p[(i + 1) & 3].y, 1.2f, c, alpha);
    }
}

}  // namespace gfx
