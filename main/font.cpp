#include "font.h"
#include <stdio.h>
#include <string.h>

namespace font {

static const float ADV = 0.72f;
static const float TRACK_RATIO = 0.06f;

// 7 段坐标：a 上, b 右上, c 右下, d 下, e 左下, f 左上, g 中
static const float SEGS[7][4] = {
    {0.17f, 0.08f, 0.55f, 0.08f},  // a
    {0.58f, 0.11f, 0.58f, 0.47f},  // b
    {0.58f, 0.53f, 0.58f, 0.89f},  // c
    {0.17f, 0.92f, 0.55f, 0.92f},  // d
    {0.14f, 0.53f, 0.14f, 0.89f},  // e
    {0.14f, 0.11f, 0.14f, 0.47f},  // f
    {0.17f, 0.50f, 0.55f, 0.50f},  // g
};

static const uint8_t DIGIT_MASK[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
};

#define G(name, ...)                                  \
    static const float name##_S[][4] = {__VA_ARGS__}; \
    static const int name##_N = sizeof(name##_S) / sizeof(name##_S[0]);

G(A, {0.04f, 1.00f, 0.30f, 0.00f}, {0.30f, 0.00f, 0.66f, 1.00f}, {0.16f, 0.62f, 0.54f, 0.62f})
G(B, {0.05f, 0.00f, 0.05f, 1.00f}, {0.05f, 0.00f, 0.44f, 0.00f}, {0.44f, 0.00f, 0.60f, 0.13f},
  {0.60f, 0.13f, 0.60f, 0.36f}, {0.60f, 0.36f, 0.44f, 0.50f}, {0.44f, 0.50f, 0.05f, 0.50f},
  {0.05f, 0.50f, 0.48f, 0.50f}, {0.48f, 0.50f, 0.64f, 0.64f}, {0.64f, 0.64f, 0.64f, 0.86f},
  {0.64f, 0.86f, 0.48f, 1.00f}, {0.48f, 1.00f, 0.05f, 1.00f})
G(C, {0.62f, 0.10f, 0.40f, 0.00f}, {0.40f, 0.00f, 0.18f, 0.04f}, {0.18f, 0.04f, 0.04f, 0.22f},
  {0.04f, 0.22f, 0.04f, 0.78f}, {0.04f, 0.78f, 0.18f, 0.96f}, {0.18f, 0.96f, 0.40f, 1.00f},
  {0.40f, 1.00f, 0.62f, 0.90f})
G(D, {0.05f, 0.00f, 0.05f, 1.00f}, {0.05f, 0.00f, 0.38f, 0.00f}, {0.38f, 0.00f, 0.60f, 0.20f},
  {0.60f, 0.20f, 0.60f, 0.80f}, {0.60f, 0.80f, 0.38f, 1.00f}, {0.38f, 1.00f, 0.05f, 1.00f})
G(E, {0.62f, 0.00f, 0.05f, 0.00f}, {0.05f, 0.00f, 0.05f, 1.00f}, {0.05f, 1.00f, 0.62f, 1.00f},
  {0.05f, 0.50f, 0.50f, 0.50f})
G(F, {0.62f, 0.00f, 0.05f, 0.00f}, {0.05f, 0.00f, 0.05f, 1.00f}, {0.05f, 0.50f, 0.50f, 0.50f})
G(G, {0.62f, 0.10f, 0.40f, 0.00f}, {0.40f, 0.00f, 0.18f, 0.04f}, {0.18f, 0.04f, 0.04f, 0.22f},
  {0.04f, 0.22f, 0.04f, 0.78f}, {0.04f, 0.78f, 0.18f, 0.96f}, {0.18f, 0.96f, 0.40f, 1.00f},
  {0.40f, 1.00f, 0.60f, 0.94f}, {0.60f, 0.94f, 0.64f, 0.78f}, {0.64f, 0.78f, 0.64f, 0.56f},
  {0.64f, 0.56f, 0.38f, 0.56f})
G(H, {0.05f, 0.00f, 0.05f, 1.00f}, {0.64f, 0.00f, 0.64f, 1.00f}, {0.05f, 0.50f, 0.64f, 0.50f})
G(I, {0.33f, 0.00f, 0.33f, 1.00f})
G(L, {0.05f, 0.00f, 0.05f, 1.00f}, {0.05f, 1.00f, 0.62f, 1.00f})
G(M, {0.04f, 1.00f, 0.04f, 0.00f}, {0.04f, 0.00f, 0.34f, 0.56f}, {0.34f, 0.56f, 0.64f, 0.00f},
  {0.64f, 0.00f, 0.64f, 1.00f})
G(N, {0.05f, 1.00f, 0.05f, 0.00f}, {0.05f, 0.00f, 0.64f, 1.00f}, {0.64f, 1.00f, 0.64f, 0.00f})
G(O, {0.33f, 0.00f, 0.53f, 0.06f}, {0.53f, 0.06f, 0.63f, 0.28f}, {0.63f, 0.28f, 0.63f, 0.72f},
  {0.63f, 0.72f, 0.53f, 0.94f}, {0.53f, 0.94f, 0.33f, 1.00f}, {0.33f, 1.00f, 0.13f, 0.94f},
  {0.13f, 0.94f, 0.03f, 0.72f}, {0.03f, 0.72f, 0.03f, 0.28f}, {0.03f, 0.28f, 0.13f, 0.06f},
  {0.13f, 0.06f, 0.33f, 0.00f})
G(P, {0.05f, 1.00f, 0.05f, 0.00f}, {0.05f, 0.00f, 0.44f, 0.00f}, {0.44f, 0.00f, 0.62f, 0.14f},
  {0.62f, 0.14f, 0.62f, 0.38f}, {0.62f, 0.38f, 0.44f, 0.52f}, {0.44f, 0.52f, 0.05f, 0.52f})
G(R, {0.05f, 1.00f, 0.05f, 0.00f}, {0.05f, 0.00f, 0.44f, 0.00f}, {0.44f, 0.00f, 0.62f, 0.14f},
  {0.62f, 0.14f, 0.62f, 0.38f}, {0.62f, 0.38f, 0.44f, 0.52f}, {0.44f, 0.52f, 0.05f, 0.52f},
  {0.40f, 0.52f, 0.64f, 1.00f})
G(S, {0.62f, 0.08f, 0.44f, 0.00f}, {0.44f, 0.00f, 0.18f, 0.00f}, {0.18f, 0.00f, 0.05f, 0.14f},
  {0.05f, 0.14f, 0.05f, 0.36f}, {0.05f, 0.36f, 0.18f, 0.48f}, {0.18f, 0.48f, 0.46f, 0.54f},
  {0.46f, 0.54f, 0.60f, 0.66f}, {0.60f, 0.66f, 0.60f, 0.86f}, {0.60f, 0.86f, 0.46f, 1.00f},
  {0.46f, 1.00f, 0.20f, 1.00f}, {0.20f, 1.00f, 0.02f, 0.92f})
G(T, {0.02f, 0.00f, 0.66f, 0.00f}, {0.34f, 0.00f, 0.34f, 1.00f})
G(V, {0.02f, 0.00f, 0.33f, 1.00f}, {0.33f, 1.00f, 0.64f, 0.00f})
G(X, {0.04f, 0.00f, 0.62f, 1.00f}, {0.62f, 0.00f, 0.04f, 1.00f})
G(Y, {0.04f, 0.00f, 0.33f, 0.50f}, {0.62f, 0.00f, 0.33f, 0.50f}, {0.33f, 0.50f, 0.33f, 1.00f})
G(PLUS, {0.12f, 0.50f, 0.54f, 0.50f}, {0.33f, 0.34f, 0.33f, 0.66f})
G(DOT, {0.30f, 0.92f, 0.34f, 0.92f})

struct GlyphRef {
    const float *segs;
    int n;
};

static bool letter(char ch, GlyphRef &g) {
    switch (ch) {
        case 'A': g = {&A_S[0][0], A_N}; return true;
        case 'B': g = {&B_S[0][0], B_N}; return true;
        case 'C': g = {&C_S[0][0], C_N}; return true;
        case 'D': g = {&D_S[0][0], D_N}; return true;
        case 'E': g = {&E_S[0][0], E_N}; return true;
        case 'F': g = {&F_S[0][0], F_N}; return true;
        case 'G': g = {&G_S[0][0], G_N}; return true;
        case 'H': g = {&H_S[0][0], H_N}; return true;
        case 'I': g = {&I_S[0][0], I_N}; return true;
        case 'L': g = {&L_S[0][0], L_N}; return true;
        case 'M': g = {&M_S[0][0], M_N}; return true;
        case 'N': g = {&N_S[0][0], N_N}; return true;
        case 'O': g = {&O_S[0][0], O_N}; return true;
        case 'P': g = {&P_S[0][0], P_N}; return true;
        case 'R': g = {&R_S[0][0], R_N}; return true;
        case 'S': g = {&S_S[0][0], S_N}; return true;
        case 'T': g = {&T_S[0][0], T_N}; return true;
        case 'V': g = {&V_S[0][0], V_N}; return true;
        case 'X': g = {&X_S[0][0], X_N}; return true;
        case 'Y': g = {&Y_S[0][0], Y_N}; return true;
        case '+': g = {&PLUS_S[0][0], PLUS_N}; return true;
        case '.': g = {&DOT_S[0][0], DOT_N}; return true;
        default: return false;
    }
}

float text_width(const char *s, float size) {
    if (!s || !*s) return 0;
    float w = 0;
    float track = size * TRACK_RATIO;
    for (const char *p = s; *p; ++p) {
        if (*p == ' ') w += size * 0.34f + track;
        else if (*p == '.') w += size * 0.30f + track;
        else w += size * ADV + track;
    }
    return w - track;
}

static void emit(const char *s, float cx, float y, float size, uint16_t color, float alpha, float lw) {
    float stroke = size * lw;
    float track = size * TRACK_RATIO;
    for (const char *p = s; *p; ++p) {
        char ch = *p;
        if (ch == ' ') { cx += size * 0.34f + track; continue; }
        if (ch == '.') { cx += size * 0.30f + track; continue; }

        if (ch >= '0' && ch <= '9') {
            uint8_t mask = DIGIT_MASK[ch - '0'];
            for (int i = 0; i < 7; i++) {
                if (!(mask & (1 << i))) continue;
                gfx::line_round(cx + SEGS[i][0] * size, y + SEGS[i][1] * size,
                                cx + SEGS[i][2] * size, y + SEGS[i][3] * size,
                                stroke, color, alpha);
            }
        } else {
            GlyphRef g;
            if (letter(ch, g)) {
                for (int i = 0; i < g.n; i++) {
                    const float *s4 = &g.segs[i * 4];
                    gfx::line_round(cx + s4[0] * size, y + s4[1] * size,
                                    cx + s4[2] * size, y + s4[3] * size,
                                    stroke, color, alpha);
                }
            }
        }
        cx += size * ADV + track;
    }
}

void draw_text(const char *s, float x, float y, float size, uint16_t color, float alpha, int align, float lw) {
    if (!s || !*s) return;
    float w = text_width(s, size);
    float cx = x;
    if (align == 1) cx = x - w * 0.5f;
    else if (align == 2) cx = x - w;
    emit(s, cx, y, size, color, alpha, lw);
}

void draw_text_shadow(const char *s, float x, float y, float size, uint16_t color,
                      uint16_t shadow, int align, float lw) {
    float off = size * 0.05f;
    draw_text(s, x, y + off, size, shadow, 0.45f, align, lw);
    draw_text(s, x, y, size, color, 1.0f, align, lw);
}

void draw_number(int v, float x, float y, float size, uint16_t color, int align, float lw) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", v);
    draw_text(buf, x, y, size, color, 1.0f, align, lw);
}

}  // namespace font
