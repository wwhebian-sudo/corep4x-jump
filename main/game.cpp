#include "game.h"
#include "audio.h"
#include "gfx.h"
#include "font.h"
#include "board.h"

#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <string.h>
#include <math.h>
#include <stdio.h>

using namespace gfx;

static const char *TAG = "jump";

// ------------------------------------------------------------------ 调试：把一帧画面通过串口回传到电脑
#define DUMP_FB_ONCE 0
#define DUMP_AT_FRAME 440
#define AUTO_DEMO 0
#define ICON_TEST 0
#if DUMP_FB_ONCE
static uint16_t *s_dump = nullptr;   // PSRAM 全屏，拼接各条带后一次性回传

static void dump_fb_once(const uint16_t *full) {
    static const char *B64 =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const int S = 2;                       // 每 2x2 取一个像素
    const int W = SCREEN_W / S, H = SCREEN_H / S;
    printf("DUMPSTART %d %d\n", W, H);
    unsigned char out[4];
    unsigned char raw[3];
    int rn = 0;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            uint16_t c = full[(y * S) * SCREEN_W + x * S];
            raw[rn++] = (unsigned char)(c >> 8);
            if (rn == 3) {
                out[0] = B64[(raw[0] >> 2) & 0x3F];
                out[1] = B64[((raw[0] & 0x03) << 4) | ((raw[1] >> 4) & 0x0F)];
                out[2] = B64[((raw[1] & 0x0F) << 2) | ((raw[2] >> 6) & 0x03)];
                out[3] = B64[raw[2] & 0x3F];
                fwrite(out, 1, 4, stdout);
                rn = 0;
            }
            raw[rn++] = (unsigned char)(c & 0xFF);
            if (rn == 3) {
                out[0] = B64[(raw[0] >> 2) & 0x3F];
                out[1] = B64[((raw[0] & 0x03) << 4) | ((raw[1] >> 4) & 0x0F)];
                out[2] = B64[((raw[1] & 0x0F) << 2) | ((raw[2] >> 6) & 0x03)];
                out[3] = B64[raw[2] & 0x3F];
                fwrite(out, 1, 4, stdout);
                rn = 0;
            }
        }
    }
    if (rn) {
        raw[2] = 0;
        out[0] = B64[(raw[0] >> 2) & 0x3F];
        out[1] = B64[((raw[0] & 0x03) << 4) | ((raw[1] >> 4) & 0x0F)];
        out[2] = B64[((raw[1] & 0x0F) << 2) | ((raw[2] >> 6) & 0x03)];
        out[3] = B64[raw[2] & 0x3F];
        fwrite(out, 1, 4, stdout);
    }
    printf("\nDUMPEND\n");
    fflush(stdout);
}
#endif


// ------------------------------------------------------------------ 尺寸
static const float TW = 132.f;    // 方块顶面菱形宽
static const float TH = 66.f;     // 方块顶面菱形高
static const float DEPTH = 44.f;  // 方块厚度
static const int MAX_BLOCKS = 24;

// 蓄力参数：满蓄力 1.35s，跳跃距离 0.55~3.55 格
// 拉长蓄力时间是为了让落点精度够细，能瞄准中心白圈
#define CHARGE_MAX 1.35f
#define JUMP_BASE  0.55f
#define JUMP_SPAN  3.00f

// ------------------------------------------------------------------ 配色（明度分层，照顾色弱）
struct Palette { uint16_t top, left, right; };

static Palette pal[6];

static uint16_t C_BG_TOP, C_BG_MID, C_BG_BOT, C_GLOW;
static uint16_t C_PIECE_HI, C_PIECE_LO, C_GOLD, C_WHITE, C_TEXT_DIM;

static void build_palette() {
    pal[0] = {rgb(240, 232, 214), rgb(170, 160, 142), rgb(120, 112, 99)};   // 暖白
    pal[1] = {rgb(160, 216, 198), rgb(106, 150, 136), rgb(72, 106, 95)};    // 薄荷
    pal[2] = {rgb(172, 198, 234), rgb(112, 136, 170), rgb(78, 96, 124)};    // 天蓝
    pal[3] = {rgb(238, 184, 166), rgb(170, 126, 112), rgb(122, 88, 78)};    // 陶土
    pal[4] = {rgb(232, 208, 142), rgb(166, 146, 96), rgb(118, 103, 66)};    // 沙金
    pal[5] = {rgb(202, 188, 224), rgb(138, 126, 158), rgb(98, 88, 112)};    // 淡紫

    C_BG_TOP = rgb(9, 12, 24);
    C_BG_MID = rgb(17, 14, 36);
    C_BG_BOT = rgb(27, 17, 44);
    C_GLOW = rgb(74, 52, 118);
    C_PIECE_HI = rgb(252, 248, 240);
    C_PIECE_LO = rgb(126, 120, 110);
    C_GOLD = rgb(255, 206, 92);
    C_WHITE = rgb(255, 255, 255);
    C_TEXT_DIM = rgb(146, 146, 178);
}

// ------------------------------------------------------------------ 背景
static uint16_t *bg = nullptr;

static inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static void build_background() {
    bg = (uint16_t *)heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!bg) return;

    // 浮点域渐变 + 4x4 Bayer 抖动，消除 RGB565 色带
    static const float BAYER4[16] = {
         0.f / 16.f,  8.f / 16.f,  2.f / 16.f, 10.f / 16.f,
        12.f / 16.f,  4.f / 16.f, 14.f / 16.f,  6.f / 16.f,
         3.f / 16.f, 11.f / 16.f,  1.f / 16.f,  9.f / 16.f,
        15.f / 16.f,  7.f / 16.f, 13.f / 16.f,  5.f / 16.f
    };

    const float gx0 = 240.f, gy0 = 300.f, gr = 360.f;

    for (int y = 0; y < SCREEN_H; y++) {
        float t = y / (float)(SCREEN_H - 1);
        float fr, fg, fb;
        if (t < 0.55f) {
            float u = t / 0.55f;
            fr = 10.f + (24.f - 10.f) * u;
            fg = 14.f + (18.f - 14.f) * u;
            fb = 34.f + (54.f - 34.f) * u;
        } else {
            float u = (t - 0.55f) / 0.45f;
            fr = 24.f + (50.f - 24.f) * u;
            fg = 18.f + (30.f - 18.f) * u;
            fb = 54.f + (84.f - 54.f) * u;
        }
        uint16_t *row = &bg[y * SCREEN_W];
        for (int x = 0; x < SCREEN_W; x++) {
            float r = fr, g = fg, b = fb;

            // 中心柔光
            float dx = (x - gx0) / gr;
            float dy = (y - gy0) / gr;
            float d2 = dx * dx + dy * dy;
            if (d2 < 1.f) {
                float a = 0.30f * (1.f - d2) * (1.f - d2);
                r += (88.f - r) * a;
                g += (62.f - g) * a;
                b += (146.f - b) * a;
            }

            float d = BAYER4[((y & 3) << 2) | (x & 3)] - 0.47f;
            int ri = (int)(r + d * 8.0f);
            int gi = (int)(g + d * 4.0f);
            int bi = (int)(b + d * 8.0f);
            if (ri < 0) { ri = 0; }
            if (ri > 255) { ri = 255; }
            if (gi < 0) { gi = 0; }
            if (gi > 255) { gi = 255; }
            if (bi < 0) { bi = 0; }
            if (bi > 255) { bi = 255; }
            row[x] = (uint16_t)(((ri & 0xF8) << 8) | ((gi & 0xFC) << 3) | (bi >> 3));
        }
    }

    // 星点：大小、亮度、少量十字光芒
    for (int i = 0; i < 280; i++) {
        uint32_t h = hash32((uint32_t)i * 2654435761u + 12345u);
        int x = (int)(h % SCREEN_W);
        int y = (int)((h >> 9) % SCREEN_H);
        float a = 0.08f + ((h >> 20) & 0xFF) / 255.f * 0.55f;
        bg[y * SCREEN_W + x] = mix(bg[y * SCREEN_W + x], C_WHITE, a);
        if (a > 0.34f && ((h >> 12) & 0x1) == 0) {
            if (x > 1) { bg[y * SCREEN_W + x - 1] = mix(bg[y * SCREEN_W + x - 1], C_WHITE, a * 0.38f); }
            if (x < SCREEN_W - 1) { bg[y * SCREEN_W + x + 1] = mix(bg[y * SCREEN_W + x + 1], C_WHITE, a * 0.38f); }
            if (y > 1) { bg[(y - 1) * SCREEN_W + x] = mix(bg[(y - 1) * SCREEN_W + x], C_WHITE, a * 0.38f); }
            if (y < SCREEN_H - 1) { bg[(y + 1) * SCREEN_W + x] = mix(bg[(y + 1) * SCREEN_W + x], C_WHITE, a * 0.38f); }
        }
    }
}

// ------------------------------------------------------------------ 游戏状态
// 方块类型：普通 + 四种加分彩蛋 + 时钟（无加分，显示游玩时长）
enum BlockType : uint8_t {
    BT_NORMAL = 0,
    BT_MUSIC,     // 音乐盒  +30
    BT_STORE,     // 便利店  +15
    BT_CUBE,      // 魔方    +10
    BT_MANHOLE,   // 井盖    +5
    BT_CLOCK,     // 时钟    显示时长，不加分
};

struct Block {
    float gx, gy;
    int tone;
    uint8_t type;
    float flash;     // 落地闪光 1→0
    float bump;      // 命中回弹
    float stayT;     // 站立停留时长，触发彩蛋
    bool scored;     // 彩蛋是否已经触发过
};

static Block blocks[MAX_BLOCKS];
static int blockCount = 0;
static int curIdx = 0;
static float nextDist = 1.6f;
static int nextDir = 0;   // 0: +gx, 1: +gy

enum State { ST_READY, ST_CHARGE, ST_FLY, ST_FALL, ST_OVER };
static State state = ST_READY;

static float camX = 240.f, camY = 306.f;
static float camTargetX = 240.f, camTargetY = 306.f;

static float charge = 0.f;
static int64_t chargeStart = 0;

// 棋子
static float pieceGx = 0.f, pieceGy = 0.f, pieceZ = 0.f;
static float pieceSquash = 0.f;
static float pieceTilt = 0.f;      // 失败倾倒
static float pieceLean = 0.f;      // 落点偏心时的轻微前倾
static float pieceScale = 1.f;

// 落地标记：告诉玩家自己到底踩在方块哪个位置
static float lmT = 0.f, lmX = 0.f, lmY = 0.f;

static float jumpStartGx = 0.f, jumpStartGy = 0.f;
static float jumpDist = 0.f;
static int jumpDir = 0;
static float flyT = 0.f;
static float flyDur = 0.42f;

static int score = 0;
static int best = 0;
static int combo = 0;          // 当前连续命中中心的次数
static int eggCount = 0;       // 已触发的彩蛋数
static float scorePop = 0.f;
static float overTime = 0.f;
static float idlePulse = 0.f;
static float playTime = 0.f;   // 本局游玩时长（时钟方块显示）
static bool touchWasDown = false;

// 粒子
struct Particle {
    float x, y, vx, vy, life, maxLife, size;
    uint16_t color;
    bool alive;
};
static Particle parts[80];

// 浮字
struct FloatText {
    char text[28];
    float x, y, life, maxLife, scale;
    uint16_t color;
    bool alive;
};
static FloatText floats[6];

// ------------------------------------------------------------------ 工具
static void spawn_particle(float x, float y, float vx, float vy, float life, float size, uint16_t c) {
    for (int i = 0; i < 80; i++) {
        if (!parts[i].alive) {
            parts[i] = {x, y, vx, vy, life, life, size, c, true};
            return;
        }
    }
}

static void spawn_float(const char *s, float x, float y, uint16_t c, float life) {
    for (int i = 0; i < 6; i++) {
        if (!floats[i].alive) {
            snprintf(floats[i].text, sizeof(floats[i].text), "%s", s);
            floats[i].x = x; floats[i].y = y;
            floats[i].life = life; floats[i].maxLife = life;
            floats[i].scale = 0.6f;
            floats[i].color = c;
            floats[i].alive = true;
            return;
        }
    }
}

static void project(float gx, float gy, float *sx, float *sy) {
    *sx = (gx - gy) * (TW * 0.5f) + camX;
    *sy = -(gx + gy) * (TH * 0.5f) + camY;
}

// 当前块的世界中心（棋子站立点）
static inline void cur_point(float *gx, float *gy) {
    *gx = blocks[curIdx].gx;
    *gy = blocks[curIdx].gy;
}

// 让某个世界坐标落在屏幕参考点 (240,306) 上
static void camera_on(float gx, float gy) {
    camTargetX = 240.f - (gx - gy) * TW * 0.5f;
    camTargetY = 306.f + (gx + gy) * TH * 0.5f;
}

// ------------------------------------------------------------------ 关卡
static void reset_game() {
    blockCount = 0;
    blocks[0].gx = 0.f; blocks[0].gy = 0.f; blocks[0].tone = 0;
    blocks[0].type = BT_NORMAL; blocks[0].flash = 0.f; blocks[0].bump = 0.f;
    blocks[0].stayT = 0.f; blocks[0].scored = false;
    blocks[1].gx = 2.4f; blocks[1].gy = 0.f; blocks[1].tone = 1;
    blocks[1].type = BT_NORMAL; blocks[1].flash = 0.f; blocks[1].bump = 0.f;
    blocks[1].stayT = 0.f; blocks[1].scored = false;
    blockCount = 2;
    curIdx = 0;
    nextDist = 2.4f;
    nextDir = 0;

    pieceGx = blocks[0].gx;
    pieceGy = blocks[0].gy;
    pieceZ = 0.f;
    pieceSquash = 0.f;
    pieceTilt = 0.f;
    pieceLean = 0.f;
    pieceScale = 1.f;

    score = 0;
    combo = 0;
    eggCount = 0;
    playTime = 0.f;
    state = ST_READY;
    overTime = 0.f;
    charge = 0.f;
    for (int i = 0; i < 80; i++) parts[i].alive = false;
    for (int i = 0; i < 6; i++) floats[i].alive = false;

    // 开局让"当前块 + 下一块"的中点居中，两块都在画面里
    camera_on((blocks[0].gx + blocks[1].gx) * 0.5f,
              (blocks[0].gy + blocks[1].gy) * 0.5f);
    camX = camTargetX;
    camY = camTargetY;
}

// 特殊方块的出现概率：前六块保持普通，之后约 14% 出彩蛋（稀有事件）
static uint8_t pick_type(int idx) {
#ifdef ICON_TEST
    return (uint8_t)(1 + (idx % 5));
#endif
    if (idx < 6) return BT_NORMAL;
    uint32_t r = hash32((uint32_t)idx * 2246822519u + 13u) % 100u;
    if (r < 3)  return BT_MUSIC;     //  3%  +30
    if (r < 6)  return BT_STORE;     //  3%  +15
    if (r < 9)  return BT_CUBE;      //  3%  +10
    if (r < 12) return BT_MANHOLE;   //  3%  +5
    if (r < 14) return BT_CLOCK;     //  2%  无加分，显示时长
    return BT_NORMAL;
}

static void block_init(int idx, float gx, float gy, int tone, uint8_t type) {
    Block &b = blocks[idx];
    b.gx = gx;
    b.gy = gy;
    b.tone = tone;
    b.type = type;
    b.flash = 0.f;
    b.bump = 0.f;
    b.stayT = 0.f;
    b.scored = false;
}

static void spawn_next_block() {
    float gx, gy;
    cur_point(&gx, &gy);
    float d = 1.70f + (hash32((uint32_t)(blockCount * 7919 + score * 131)) % 1000) / 1000.f * (0.55f + fminf(score * 0.018f, 0.60f));
    int dir = (int)(hash32((uint32_t)(blockCount * 104729 + 7)) & 1);
    int tone = 1 + (int)(hash32((uint32_t)(blockCount * 31 + 3)) % 5);

    if (blockCount >= MAX_BLOCKS) {
        // 环形回收：整体前移
        memmove(&blocks[0], &blocks[1], sizeof(Block) * (MAX_BLOCKS - 1));
        blockCount = MAX_BLOCKS - 1;
        curIdx--;
    }
    int idx = blockCount++;
    uint8_t type = pick_type(idx);
    if (dir == 0) block_init(idx, gx + d, gy, tone, type);
    else          block_init(idx, gx, gy + d, tone, type);
    nextDist = d;
    nextDir = dir;
}

// 椭圆环（描边），用于目标中心白圈
static void ellipse_ring(float cx, float cy, float rx, float ry, float w,
                         uint16_t c, float a) {
    const int N = 36;
    float px = cx + rx, py = cy;
    for (int i = 1; i <= N; i++) {
        float t = (float)i / (float)N * 6.28318f;
        float x = cx + cosf(t) * rx;
        float y = cy + sinf(t) * ry;
        line_round(px, py, x, y, w, c, a);
        px = x; py = y;
    }
}

// ------------------------------------------------------------------ 彩蛋方块顶面图标
static void draw_egg_icon(const Block &b, float sx, float sy, float hw, float hh) {
    switch (b.type) {
        case BT_MUSIC: {
            // 黑胶唱片：同心椭圆 + 旋转走向线 + 金色中心标签
            ellipse(sx, sy, hw * 0.68f, hh * 0.68f, rgb(16, 14, 20), 0.94f);
            ellipse(sx, sy, hw * 0.56f, hh * 0.56f, rgb(36, 32, 44), 0.55f);
            ellipse(sx, sy, hw * 0.44f, hh * 0.44f, rgb(18, 16, 24), 0.55f);
            ellipse(sx, sy, hw * 0.32f, hh * 0.32f, rgb(36, 32, 44), 0.5f);
            float ang = idlePulse * 2.2f;
            float ex = cosf(ang) * hw * 0.46f, ey = sinf(ang) * hh * 0.46f;
            line_round(sx - ex, sy - ey, sx + ex, sy + ey, 2.0f, rgb(128, 120, 108), 0.40f);
            ellipse(sx, sy, hw * 0.15f, hh * 0.15f, C_GOLD, 0.96f);
            break;
        }
        case BT_STORE: {
            // 便利店：白招牌 + 红色横条 + 深色门
            ellipse(sx, sy, hw * 0.70f, hh * 0.70f, rgb(242, 240, 233), 0.92f);
            line_round(sx - hw * 0.50f, sy - hh * 0.18f,
                       sx + hw * 0.28f, sy - hh * 0.57f, 5.0f, rgb(226, 92, 78), 0.90f);
            V2 door[4] = {
                {sx - hw * 0.30f, sy + hh * 0.06f},
                {sx - hw * 0.02f, sy - hh * 0.08f},
                {sx - hw * 0.02f, sy + hh * 0.36f},
                {sx - hw * 0.30f, sy + hh * 0.50f}};
            quad_aa(door, rgb(52, 50, 58), 0.90f);
            ellipse(sx - hw * 0.25f, sy + hh * 0.24f, 1.8f, 1.8f, C_GOLD, 0.90f);
            break;
        }
        case BT_CUBE: {
            // 魔方：2x2 小菱形棋盘 + 十字亮线
            float qw = hw * 0.5f, qh = hh * 0.5f;
            for (int j = 0; j < 2; j++) {
                for (int i = 0; i < 2; i++) {
                    float ox = ((float)i - 0.5f) * qw;
                    float oy = ((float)j - 0.5f) * qh;
                    uint16_t c = ((i + j) & 1) ? rgb(70, 64, 96) : rgb(210, 204, 232);
                    diamond(sx + ox, sy + oy, qw - 0.8f, qh - 0.8f, c, 0.95f);
                }
            }
            line_round(sx - qw, sy, sx + qw, sy, 1.4f, C_WHITE, 0.28f);
            line_round(sx, sy - qh, sx, sy + qh, 1.4f, C_WHITE, 0.28f);
            break;
        }
        case BT_MANHOLE: {
            // 井盖：灰圆盘 + 同心环 + 十字辐条
            ellipse(sx, sy, hw * 0.62f, hh * 0.62f, rgb(98, 100, 108), 0.92f);
            ellipse(sx, sy, hw * 0.52f, hh * 0.52f, rgb(74, 76, 84), 0.55f);
            ellipse(sx, sy, hw * 0.36f, hh * 0.36f, rgb(98, 100, 108), 0.45f);
            line_round(sx - hw * 0.50f, sy, sx + hw * 0.50f, sy, 2.0f, rgb(50, 52, 58), 0.50f);
            line_round(sx, sy - hh * 0.50f, sx, sy + hh * 0.50f, 2.0f, rgb(50, 52, 58), 0.50f);
            break;
        }
        case BT_CLOCK: {
            // 时钟：表盘 + 刻度 + 指针（显示本局游玩时长）
            ellipse(sx, sy, hw * 0.64f, hh * 0.64f, rgb(238, 238, 244), 0.95f);
            ellipse(sx, sy, hw * 0.57f, hh * 0.57f, rgb(206, 206, 218), 0.30f);
            for (int k = 0; k < 12; k++) {
                float a = (float)k / 12.f * 6.28318f;
                float r0 = 0.46f, r1 = (k % 3 == 0) ? 0.56f : 0.52f;
                line_round(sx + cosf(a) * hw * r0, sy + sinf(a) * hh * r0,
                           sx + cosf(a) * hw * r1, sy + sinf(a) * hh * r1,
                           (k % 3 == 0) ? 2.0f : 1.3f, rgb(70, 68, 84), 0.75f);
            }
            int mins = (int)(playTime / 60.f) % 60;
            int secs = (int)playTime % 60;
            float am = ((float)mins / 60.f) * 6.28318f - 1.5708f;
            float as = ((float)secs / 60.f) * 6.28318f - 1.5708f;
            line_round(sx, sy, sx + cosf(am) * hw * 0.28f, sy + sinf(am) * hh * 0.28f,
                       2.6f, rgb(40, 38, 52), 0.90f);
            line_round(sx, sy, sx + cosf(as) * hw * 0.44f, sy + sinf(as) * hh * 0.44f,
                       1.5f, rgb(198, 68, 58), 0.90f);
            ellipse(sx, sy, 2.4f, 2.4f, rgb(40, 38, 52), 0.95f);
            break;
        }
        default: break;
    }
}

// ------------------------------------------------------------------ 绘制方块
static void draw_block(const Block &b, int idx) {
    float sx, sy;
    project(b.gx, b.gy, &sx, &sy);
    sy += b.bump;

    float hw = TW * 0.5f, hh = TH * 0.5f;
    const Palette &p = pal[b.tone % 6];

    float fl = b.flash;
    uint16_t cTop = mix(p.top, C_WHITE, fl * 0.75f);
    uint16_t cL = mix(p.left, C_WHITE, fl * 0.4f);
    uint16_t cR = mix(p.right, C_WHITE, fl * 0.4f);

    // 地面投影：只留下方块外侧可见的一圈
    shadow_ellipse(sx, sy + DEPTH + hh * 1.05f, hw * 0.92f, hh * 0.62f, rgb(0, 0, 0), 0.42f);

    // 左侧面（上亮下暗，模拟垂直方向的环境光衰减）
    V2 L[4] = {
        {sx - hw, sy}, {sx, sy + hh},
        {sx, sy + hh + DEPTH}, {sx - hw, sy + DEPTH}};
    quad_grad_aa(L, cL, shade(cL, 0.74f));

    // 右侧面
    V2 R[4] = {
        {sx, sy + hh}, {sx + hw, sy},
        {sx + hw, sy + DEPTH}, {sx, sy + hh + DEPTH}};
    quad_grad_aa(R, cR, shade(cR, 0.70f));

    // 侧面顶部一道受光边
    line_round(sx - hw, sy, sx, sy + hh, 1.6f, mix(cL, C_WHITE, 0.30f), 0.35f);
    line_round(sx, sy + hh, sx + hw, sy, 1.6f, mix(cR, C_WHITE, 0.22f), 0.30f);

    // 顶面（远端亮、近端稍暗，形成受光感）
    diamond_grad(sx, sy, hw, hh, mix(cTop, C_WHITE, 0.14f), shade(cTop, 0.90f));

    // 底面接触暗边 —— 让方块"坐"在地上
    diamond_edge(sx, sy + DEPTH + 0.5f, hw, hh, rgb(0, 0, 0), 0.48f);

    // 顶面边缘高光
    diamond_edge(sx, sy, hw - 0.5f, hh - 0.5f, mix(cTop, C_WHITE, 0.55f), 0.42f);

    // 顶面细微纹理：中心一点亮斑（普通块才画，否则会盖住彩蛋图案）
    if (idx == curIdx && b.type == BT_NORMAL) {
        ellipse(sx, sy, hw * 0.30f, hh * 0.30f, mix(cTop, C_WHITE, 0.18f), 0.5f);
    }

    // 彩蛋方块图案
    if (b.type != BT_NORMAL) {
        draw_egg_icon(b, sx, sy, hw, hh);
        // 已吃掉彩蛋的块打个暗色勾选感：压一层淡光
        if (b.scored) {
            ellipse(sx, sy, hw * 0.72f, hh * 0.72f, C_GOLD, 0.10f);
        }
    }

    // 目标块中心白圈：Perfect 的瞄准点（蓄力时也要可见，方便对时机）
    if (idx == blockCount - 1 && (state == ST_READY || state == ST_CHARGE)) {
        float pulse = 0.72f + 0.24f * sinf(idlePulse * 4.0f);
        ellipse_ring(sx, sy, hw * 0.10f, hh * 0.10f, 2.0f, C_WHITE, pulse * 0.85f);
        ellipse(sx, sy, hw * 0.055f, hh * 0.055f, C_WHITE, 0.55f);
    }
}

static void draw_piece() {
    float sx, sy;
    project(pieceGx, pieceGy, &sx, &sy);

    // 站在方块上时跟着方块的下沉一起动，否则会错位浮空
    bool onBlock = (state == ST_READY || state == ST_CHARGE);
    if (onBlock && blockCount > 0) sy += blocks[curIdx].bump;

    float groundY = sy;   // 方块顶面中心（棋子站的地方）
    float y = groundY - pieceZ;

    float w = 46.f * (1.f + 0.30f * pieceSquash) * pieceScale;
    float h = 64.f * (1.f - 0.40f * pieceSquash) * pieceScale;
    float rx = w * 0.5f;
    float ry = w * 0.20f;

    // 倾倒时整体旋转由偏移近似
    float tiltTotal = pieceTilt + pieceLean;
    float tiltDx = sinf(tiltTotal) * h * 0.7f;
    float tiltDy = (1.f - cosf(tiltTotal)) * h * 0.5f;
    float cx = sx + tiltDx;
    float baseY = y + tiltDy;

    if (pieceZ > 3.f) {
        // 只有离地飞的时候才需要落点投影
        float shrink = 1.f - fminf(pieceZ / 220.f, 0.55f);
        shadow_ellipse(sx, groundY + 2.f, 24.f * shrink, 10.f * shrink, rgb(0, 0, 0), 0.36f * shrink);
    } else {
        // 站在方块上：只留紧贴底面的一圈接触暗影，把棋子"焊"在顶面上
        ellipse(cx, baseY + 1.2f, rx * 1.12f, ry * 1.25f, rgb(0, 0, 0), 0.34f);
    }

    // 圆柱主体：逐列着色
    int x0 = (int)floorf(cx - rx), x1 = (int)ceilf(cx + rx);
    for (int px = x0; px <= x1; px++) {
        float t = (px + 0.5f - cx) / rx;
        if (t < -1.f || t > 1.f) continue;
        float lum = 0.55f + 0.52f * expf(-powf((t + 0.34f) * 2.05f, 2.f));
        uint16_t c = mix(C_PIECE_LO, C_PIECE_HI, fminf(lum, 1.0f));
        float top = baseY - h;
        int iy0 = (int)floorf(top);
        int iy1 = (int)ceilf(baseY);
        for (int py = iy0; py <= iy1; py++) {
            if (!in_band(py) || (unsigned)px >= SCREEN_W) continue;
            // 竖直方向轻微渐暗
            float v = (py - top) / h;
            uint16_t cc = mix(c, shade(c, 0.86f), v * 0.55f);
            fb[(py - band_y0) * SCREEN_W + px] = cc;
        }
    }

    // 底部圆角（压深一档，和接触暗影接上）
    ellipse(cx, baseY, rx, ry, mix(C_PIECE_LO, C_PIECE_HI, 0.10f));
    // 顶部亮面
    ellipse(cx, baseY - h, rx, ry, mix(C_PIECE_HI, C_WHITE, 0.25f));
    // 顶部高光小弧
    ellipse(cx - rx * 0.16f, baseY - h - ry * 0.18f, rx * 0.42f, ry * 0.45f, C_WHITE, 0.55f);

    // 左侧一条细高光，强化立体
    float hx = cx - rx * 0.55f;
    for (int py = (int)(baseY - h + ry); py < (int)(baseY - ry); py++) {
        float v = (py - (baseY - h)) / h;
        float a = 0.20f * (1.f - fabsf(v - 0.35f) * 1.6f);
        if (a > 0) {
            for (int d = 0; d < 2; d++) blend((int)hx + d, py, C_WHITE, a);
        }
    }
}

static void draw_charge_fx() {
    if (state != ST_CHARGE) return;
    float sx, sy;
    project(pieceGx, pieceGy, &sx, &sy);
    float groundY = sy;

    for (int i = 0; i < 3; i++) {
        float phase = fmodf(charge * 1.9f + i * 0.34f, 1.f);
        float rr = TW * 0.5f * (1.f - phase * 0.70f);
        float a = 0.30f * (1.f - phase) * (0.4f + charge * 0.6f);
        diamond_edge(sx, groundY, rr, rr * 0.5f, mix(pal[blocks[curIdx].tone % 6].top, C_WHITE, 0.6f), a);
    }
}

static void step_particles(float dt) {
    for (int i = 0; i < 80; i++) {
        Particle &p = parts[i];
        if (!p.alive) continue;
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.vy += 420.f * dt;
        p.vx *= (1.f - 1.8f * dt);
        p.life -= dt;
        if (p.life <= 0) p.alive = false;
    }
}

static void draw_particles() {
    for (int i = 0; i < 80; i++) {
        Particle &p = parts[i];
        if (!p.alive) continue;
        float a = p.life / p.maxLife;
        circle(p.x, p.y, p.size * (0.35f + 0.65f * a), p.color, a * 0.9f);
    }
}

static void step_floats(float dt) {
    for (int i = 0; i < 6; i++) {
        FloatText &f = floats[i];
        if (!f.alive) continue;
        f.life -= dt;
        if (f.life <= 0) f.alive = false;
    }
}

static void draw_floats() {
    for (int i = 0; i < 6; i++) {
        FloatText &f = floats[i];
        if (!f.alive) continue;
        float t = 1.f - f.life / f.maxLife;
        float a = f.life / f.maxLife;
        float y = f.y - t * 34.f;
        float s = f.scale * (1.f + 0.9f * expf(-t * 7.f));
        font::draw_text(f.text, f.x, y, s, f.color, a, 1, 0.16f);
    }
}

static void draw_hud() {
    char buf[24];

    // 分数
    snprintf(buf, sizeof(buf), "%d", score);
    font::draw_text("SCORE", 30, 24, 13, C_TEXT_DIM, 0.85f, 0, 0.16f);
    float sc = 1.f + scorePop * 0.45f;
    font::draw_text_shadow(buf, 30, 42 - scorePop * 6.f, 62.f * sc, C_WHITE, rgb(0, 0, 0), 0, 0.15f);

    // 最高分
    font::draw_text("BEST", 450, 26, 13, C_TEXT_DIM, 0.8f, 2, 0.16f);
    snprintf(buf, sizeof(buf), "%d", best);
    font::draw_text(buf, 450, 46, 26, rgb(206, 206, 230), 0.9f, 2, 0.15f);

    // 连击：连续命中中心，每次 +2/+4/+6…封顶 +32
    if (combo >= 2) {
        snprintf(buf, sizeof(buf), "X%d  +%d", combo, fminf((float)combo * 2.f, 32.f) > 0 ? (int)fminf((float)combo * 2.f, 32.f) : 0);
        font::draw_text(buf, 450, 84, 19, C_GOLD, 0.95f, 2, 0.17f);
    }

    // 底部提示（只在还没得分时出现，避免压住方块）
    if (state == ST_READY && score == 0) {
        float a = 0.35f + 0.35f * sinf(idlePulse * 3.2f);
        font::draw_text("HOLD TO CHARGE", 240, 436, 17, C_TEXT_DIM, a + 0.25f, 1, 0.17f);
    }
}

static void draw_over() {
    fill_rect_blend(0, 0, SCREEN_W, SCREEN_H, rgb(4, 6, 14), 0.72f);

    char buf[24];
    font::draw_text("GAME OVER", 240, 178, 34, rgb(236, 236, 246), 0.95f, 1, 0.16f);

    snprintf(buf, sizeof(buf), "%d", score);
    font::draw_text(buf, 240, 234, 92, C_WHITE, 1.0f, 1, 0.15f);

    snprintf(buf, sizeof(buf), "BEST %d", best);
    font::draw_text(buf, 240, 348, 20, C_TEXT_DIM, 0.95f, 1, 0.16f);

    if (overTime > 0.6f) {
        float a = 0.45f + 0.45f * sinf(overTime * 3.0f);
        font::draw_text("TAP TO PLAY AGAIN", 240, 400, 16, C_WHITE, a, 1, 0.17f);
    }
}

// ------------------------------------------------------------------ 逻辑
static void do_jump() {
    jumpStartGx = pieceGx;
    jumpStartGy = pieceGy;
    jumpDist = JUMP_BASE + JUMP_SPAN * charge;
    jumpDir = nextDir;
    flyT = 0.f;
    flyDur = 0.34f + jumpDist * 0.045f;
    state = ST_FLY;
    audio_play(SFX_JUMP);
}

static void land() {
    // 落点就是棋子真实停在的位置，不再吸附
    float sx, sy;
    project(pieceGx, pieceGy, &sx, &sy);
    float groundY = sy + DEPTH;

    const Block &tgt = blocks[blockCount - 1];
    float dx = pieceGx - tgt.gx;
    float dy = pieceGy - tgt.gy;
    // 方块顶面在世界坐标里是 1x1 的格子，等距投影后是菱形：|dx| + |dy| <= 1
    float manhattan = fabsf(dx) + fabsf(dy);

    if (manhattan <= 1.0f) {
        // 白圈命中判定：距中心 0.10 格以内，必须真的踩准
        float dr = sqrtf(dx * dx + dy * dy);
        bool center = dr <= 0.10f;

        if (center) {
            // 命中白圈就正对中心站定，避免"完美了却还是歪的"
            pieceGx = tgt.gx;
            pieceGy = tgt.gy;
            combo++;
            int add = combo * 2;          // 2 / 4 / 6 / 8 … 封顶 32
            if (add > 32) add = 32;
            score += add;
            audio_play(SFX_PERFECT);
            char buf[24];
            snprintf(buf, sizeof(buf), "PERFECT +%d", add);
            spawn_float(buf, 240.f, 190.f, C_GOLD, 0.95f);
            for (int i = 0; i < 18; i++) {
                float ang = (float)i / 18.f * 6.28318f;
                float spd = 130.f + (hash32(i * 977 + score) % 90);
                spawn_particle(sx, groundY - 20.f, cosf(ang) * spd, sinf(ang) * spd - 40.f,
                               0.55f + (i % 3) * 0.12f, 3.4f, C_GOLD);
            }
        } else {
            combo = 0;
            score += 1;
            audio_play(SFX_LAND);
            for (int i = 0; i < 7; i++) {
                float ang = -3.14159f * (0.15f + 0.7f * i / 6.f);
                spawn_particle(sx + (i - 3) * 4.f, groundY, cosf(ang) * 55.f, sinf(ang) * 30.f - 20.f,
                               0.35f, 2.6f, rgb(210, 205, 195));
            }
        }

        blocks[curIdx].flash = 0.f;
        curIdx = blockCount - 1;
        pieceZ = 0.f;                    // 停在真实落点，不吸附到中心
        blocks[curIdx].flash = 1.f;
        blocks[curIdx].bump = -4.f;
        blocks[curIdx].stayT = 0.f;
        scorePop = 1.f;
        // 落在偏心位置时轻轻歪一下，越靠边越明显
        float lean = 0.f;
        if (manhattan > 0.70f) {
            float off = (pieceGx - tgt.gx) + (pieceGy - tgt.gy);
            lean = fmaxf(-0.15f, fminf(0.15f, off * 0.35f));
        }
        pieceLean = lean;
        lmT = 0.55f;
        lmX = sx;
        lmY = sy;   // 方块顶面中心，和棋子落点同一平面
        if (score > best) best = score;

        spawn_next_block();

        pieceSquash = 0.55f;
        state = ST_READY;
        charge = 0.f;
    } else {
        // 摔落
        state = ST_FALL;
        pieceTilt = 0.f;
        combo = 0;
        audio_play(SFX_FAIL);
    }
}

static void update(float dt) {
    idlePulse += dt;
    scorePop = fmaxf(0.f, scorePop - dt * 4.5f);
    if (pieceSquash > 0) pieceSquash = fmaxf(0.f, pieceSquash - dt * 4.0f);
    if (state != ST_READY) pieceLean += (0.f - pieceLean) * fminf(1.f, dt * 8.0f);
    if (lmT > 0.f) lmT = fmaxf(0.f, lmT - dt);
    if (state == ST_OVER) overTime += dt;
    if (state != ST_OVER) playTime += dt;
    step_particles(dt);
    step_floats(dt);

    // 彩蛋：站在特殊方块上别动，2 秒后触发加分
    if (state == ST_READY && blockCount > 0) {
        Block &b = blocks[curIdx];
        if (b.type != BT_NORMAL && !b.scored) {
            b.stayT += dt;
            if (b.stayT >= 2.0f) {
                b.scored = true;
                int add = 0;
                const char *name = "";
                switch (b.type) {
                    case BT_MUSIC:   add = 30; name = "MUSIC BOX"; break;
                    case BT_STORE:   add = 15; name = "STORE";     break;
                    case BT_CUBE:    add = 10; name = "CUBE";      break;
                    case BT_MANHOLE: add = 5;  name = "MANHOLE";   break;
                    case BT_CLOCK:   add = 0;  name = "CLOCK";     break;
                    default: break;
                }
                if (add > 0) {
                    score += add;
                    eggCount++;
                    switch (b.type) {
                        case BT_MUSIC:   audio_play(SFX_MUSIC);   break;
                        case BT_STORE:   audio_play(SFX_STORE);   break;
                        case BT_CUBE:    audio_play(SFX_CUBE);    break;
                        case BT_MANHOLE: audio_play(SFX_MANHOLE); break;
                        default: break;
                    }
                    if (score > best) best = score;
                    scorePop = 1.f;
                    char buf[28];
                    snprintf(buf, sizeof(buf), "%s +%d", name, add);
                    spawn_float(buf, 240.f, 214.f, C_GOLD, 1.15f);

                    float bx, by;
                    project(b.gx, b.gy, &bx, &by);
                    for (int i = 0; i < 22; i++) {
                        float ang = (float)i / 22.f * 6.28318f;
                        float spd = 90.f + (hash32(i * 613 + score) % 110);
                        spawn_particle(bx, by - 14.f, cosf(ang) * spd, sinf(ang) * spd - 60.f,
                                       0.65f + (i % 4) * 0.10f, 3.0f,
                                       b.type == BT_MUSIC ? rgb(255, 214, 120) : C_GOLD);
                    }
                }
            }
        }
    }

    for (int i = 0; i < blockCount; i++) {
        if (blocks[i].flash > 0) blocks[i].flash = fmaxf(0.f, blocks[i].flash - dt * 2.6f);
        if (blocks[i].bump < 0) blocks[i].bump = fminf(0.f, blocks[i].bump + dt * 26.f);
    }

    // 触摸
    uint16_t tx = 0, ty = 0;
    bool pressed = false;
    board_touch_read(&tx, &ty, &pressed);

#if AUTO_DEMO
    // 自动演示：普通块 0.5s 后起跳，彩蛋块先停 2.3s 吃加分；
    // 落点故意带交替偏差，用来验证"落在哪就停哪"
    {
        static float waitT = 0.f;
        static bool holding = false;
        static int jumpNo = 0;
        if (state == ST_READY && !holding) {
            Block &cb = blocks[curIdx];
            float need_wait = (cb.type != BT_NORMAL && !cb.scored) ? 2.3f : 0.5f;
            waitT += dt;
            if (waitT > need_wait) { holding = true; pressed = true; waitT = 0.f; }
        } else if (holding) {
            pressed = true;
            if (state == ST_CHARGE) {
                static const float BIAS[3] = {0.0f, 0.26f, -0.24f};
                const Block &tg = blocks[blockCount - 1];
                // 从棋子当前实际位置量到目标块中心的沿轴距离，自己修正累积偏差
                float along = (nextDir == 0) ? (tg.gx - pieceGx) : (tg.gy - pieceGy);
                if (along < 0.1f) along = 0.1f;
                float want = along + BIAS[jumpNo % 3];
                if (want < 0.7f) want = 0.7f;
                float needCharge = (want - JUMP_BASE) / JUMP_SPAN;
                if (needCharge < 0.f) needCharge = 0.f;
                if (charge >= needCharge) { pressed = false; holding = false; jumpNo++; }
            } else if (state == ST_FLY || state == ST_FALL) {
                pressed = false;
                holding = false;
            }
        }
    }
#endif

    // 状态机
    switch (state) {
        case ST_READY:
            if (pressed && !touchWasDown) {
                state = ST_CHARGE;
                chargeStart = esp_timer_get_time();
                charge = 0.f;
            }
            break;

        case ST_CHARGE: {
            charge = (esp_timer_get_time() - chargeStart) / 1000000.f / CHARGE_MAX;
            if (charge > 1.f) charge = 1.f;
            pieceSquash = charge * 0.85f;
            if (!pressed) {
                do_jump();
            }
            break;
        }

        case ST_FLY: {
            flyT += dt;
            float u = flyT / flyDur;
            if (u >= 1.f) {
                u = 1.f;
                float gx = jumpStartGx, gy = jumpStartGy;
                if (jumpDir == 0) gx += jumpDist; else gy += jumpDist;
                pieceGx = gx; pieceGy = gy; pieceZ = 0.f;
                land();
            } else {
                float gx = jumpStartGx, gy = jumpStartGy;
                if (jumpDir == 0) gx += jumpDist * u; else gy += jumpDist * u;
                pieceGx = gx; pieceGy = gy;
                float H = 62.f + jumpDist * 26.f;
                pieceZ = 4.f * H * u * (1.f - u);
                pieceSquash = -0.15f * sinf(u * 3.14159f);
            }
            break;
        }

        case ST_FALL: {
            pieceTilt += dt * 3.2f;
            if (pieceTilt > 1.35f) pieceTilt = 1.35f;
            pieceZ -= dt * 380.f;
            if (pieceZ < -260.f) {
                state = ST_OVER;
                overTime = 0.f;
            }
            break;
        }

        case ST_OVER:
            if (pressed && !touchWasDown && overTime > 0.5f) {
                reset_game();
            }
            break;
    }
    touchWasDown = pressed;

    // 相机：飞行中跟棋子，平时取"当前块与目标块的中点"
    float cgx, cgy;
    cur_point(&cgx, &cgy);
    if (state == ST_FLY || state == ST_FALL) {
        camera_on(pieceGx, pieceGy);
    } else {
        const Block &tgt = blocks[blockCount - 1];
        camera_on((cgx + tgt.gx) * 0.5f, (cgy + tgt.gy) * 0.5f);
    }
    float k = fminf(1.f, dt * 7.0f);
    camX += (camTargetX - camX) * k;
    camY += (camTargetY - camY) * k;
}

// ------------------------------------------------------------------ 渲染
// 1px 抗锯齿软线（网格用），先把线段裁剪到当前条带再步进
static void soft_line(float x0, float y0, float x1, float y1, uint16_t c, float a) {
    float dx = x1 - x0, dy = y1 - y0;
    float t0f = 0.f, t1f = 1.f;
    if (fabsf(dy) > 0.00001f) {
        float ta = ((float)band_y0 - y0) / dy;
        float tb = ((float)band_y1 - y0) / dy;
        if (ta > tb) { float t = ta; ta = tb; tb = t; }
        t0f = fmaxf(t0f, ta);
        t1f = fminf(t1f, tb);
    } else if (y0 < (float)band_y0 || y0 >= (float)band_y1) {
        return;
    }
    if (t1f <= t0f) return;

    float ax = x0 + dx * t0f, ay = y0 + dy * t0f;
    float bx = x0 + dx * t1f, by = y0 + dy * t1f;
    float ddx = bx - ax, ddy = by - ay;
    int steps = (int)(fabsf(ddx) > fabsf(ddy) ? fabsf(ddx) : fabsf(ddy));
    if (steps <= 0) { blend((int)ax, (int)ay, c, a); return; }
    float sx = ddx / steps, sy = ddy / steps;
    float x = ax, y = ay;
    for (int i = 0; i <= steps; i++) {
        blend((int)(x + 0.5f), (int)(y + 0.5f), c, a);
        x += sx; y += sy;
    }
}

// 等距地面网格 —— 给悬空方块一个空间参照
static void draw_grid() {
    float cgx, cgy;
    cur_point(&cgx, &cgy);
    const float R = 12.f;
    const uint16_t cMinor = rgb(120, 150, 220);
    const uint16_t cMajor = rgb(150, 180, 245);

    int g0 = (int)floorf(cgx - R), g1 = (int)ceilf(cgx + R);
    for (int k = g0; k <= g1; k++) {
        if (((k % 2) + 2) % 2) continue;
        float x0, y0, x1, y1;
        project((float)k, cgy - R, &x0, &y0);
        project((float)k, cgy + R, &x1, &y1);
        bool major = (((k % 8) + 8) % 8) == 0;
        soft_line(x0, y0, x1, y1, major ? cMajor : cMinor, major ? 0.19f : 0.085f);
    }
    g0 = (int)floorf(cgy - R); g1 = (int)ceilf(cgy + R);
    for (int k = g0; k <= g1; k++) {
        if (((k % 2) + 2) % 2) continue;
        float x0, y0, x1, y1;
        project(cgx - R, (float)k, &x0, &y0);
        project(cgx + R, (float)k, &x1, &y1);
        bool major = (((k % 8) + 8) % 8) == 0;
        soft_line(x0, y0, x1, y1, major ? cMajor : cMinor, major ? 0.19f : 0.085f);
    }
}

static void render() {
    // 方块按深度排序（远处先画）
    static int order[MAX_BLOCKS];
    for (int i = 0; i < blockCount; i++) order[i] = i;
    for (int i = 1; i < blockCount; i++) {
        int k = order[i];
        float ks = blocks[k].gx + blocks[k].gy;
        int j = i - 1;
        while (j >= 0 && (blocks[order[j]].gx + blocks[order[j]].gy) < ks) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = k;
    }

    int64_t tb = 0, tg = 0, tw = 0, th = 0, tf = 0;
    for (int by = 0; by < SCREEN_H; by += BAND_H) {
        int bh = BAND_H;
        if (by + bh > SCREEN_H) bh = SCREEN_H - by;

        int64_t ta = esp_timer_get_time();
        begin_band(by, bh);
        int64_t t0 = esp_timer_get_time();

        draw_grid();
        int64_t t1 = esp_timer_get_time();

        for (int i = 0; i < blockCount; i++) {
            int idx = order[i];
            if (idx < curIdx - 1) continue;   // 更早的方块不再绘制
            float sx, sy;
            project(blocks[idx].gx, blocks[idx].gy, &sx, &sy);
            if (sx < -110 || sx > SCREEN_W + 110 || sy < -80 || sy > SCREEN_H + 120) continue;
            draw_block(blocks[idx], idx);
        }

        draw_charge_fx();
        draw_particles();
        if (lmT > 0.f) {
            float u = 1.f - lmT / 0.55f;
            float rr = 5.f + u * 26.f;
            ellipse_ring(lmX, lmY, rr, rr * 0.5f, 1.8f, C_WHITE, (1.f - u) * 0.55f);
        }
        draw_piece();
        draw_floats();
        int64_t t2 = esp_timer_get_time();

        draw_hud();
        if (state == ST_OVER) draw_over();
        int64_t t3 = esp_timer_get_time();

#if DUMP_FB_ONCE
        if (s_dump) memcpy(s_dump + by * SCREEN_W, fb, (size_t)bh * SCREEN_W * 2);
#endif
        end_band();
        int64_t t4 = esp_timer_get_time();

        tb += t0 - ta; tg += t1 - t0; tw += t2 - t1;
        th += t3 - t2; tf += t4 - t3;
    }

    static int profN = 0;
    if (profN < 6) {
        ESP_LOGI(TAG, "prof bg=%.2f grid=%.2f world=%.2f hud=%.2f flush=%.2f ms",
                 tb / 1000.f, tg / 1000.f, tw / 1000.f, th / 1000.f, tf / 1000.f);
        profN++;
    }
}

// ------------------------------------------------------------------ 入口
void game_run() {
    build_palette();
    build_background();
    set_bg(bg);
    reset_game();

    ESP_LOGI(TAG, "game start, bandfb=%p bg=%p", (void *)fb, (void *)bg);

#if DUMP_FB_ONCE
    s_dump = (uint16_t *)heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    bool dumped = false;
#endif

    int64_t last = esp_timer_get_time();
    int64_t tFps = last;
    int frame = 0;
    while (1) {
        int64_t now = esp_timer_get_time();
        float dt = (now - last) / 1000000.f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;

        update(dt);
        render();
#if DUMP_FB_ONCE
        if (!dumped && s_dump && frame >= DUMP_AT_FRAME) { dumped = true; dump_fb_once(s_dump); }
#endif
        frame++;
        if (frame % 30 == 0) {
            ESP_LOGI(TAG, "fps %.1f", 30000000.f / (float)(esp_timer_get_time() - tFps));
            tFps = esp_timer_get_time();
        }
        // 不等固定 tick，靠 render/flush 自身的节奏；只在极快时让出一小下
        static int64_t tPrev = 0;
        int64_t tNow = esp_timer_get_time();
        if (tPrev && (tNow - tPrev) < 10000) {
            vTaskDelay(1);
        }
        tPrev = tNow;
    }
}
