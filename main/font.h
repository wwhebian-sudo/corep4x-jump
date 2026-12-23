// 矢量笔画字体：7 段数码管风格数字 + 手绘字母，任意缩放下都保持锐利
#pragma once
#include <stdint.h>
#include "gfx.h"

namespace font {

// align: 0 左对齐, 1 居中, 2 右对齐
float text_width(const char *s, float size);
void draw_text(const char *s, float x, float y, float size, uint16_t color,
               float alpha = 1.0f, int align = 0, float lw = 0.15f);
// 带柔和投影，用于 HUD
void draw_text_shadow(const char *s, float x, float y, float size, uint16_t color,
                      uint16_t shadow, int align = 0, float lw = 0.15f);
void draw_number(int v, float x, float y, float size, uint16_t color,
                 int align = 0, float lw = 0.15f);

}  // namespace font
