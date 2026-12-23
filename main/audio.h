#pragma once

#include <stdbool.h>

// 音效编号
enum {
    SFX_GUN = 0,     // 机炮单发
    SFX_LASER,       // 激光滋滋
    SFX_PLASMA,      // 等离子啾
    SFX_MISSILE,     // 导弹发射
    SFX_HIT,         // 命中金属
    SFX_EXP_S,       // 小爆炸
    SFX_EXP_M,       // 中爆炸
    SFX_EXP_L,       // 大爆炸
    SFX_PICKUP,      // 吃道具
    SFX_POWER,       // 武器升级
    SFX_COIN,        // 勋章
    SFX_BOMB,        // 炸弹
    SFX_ALERT,       // Boss 警报
    SFX_HURT,        // 玩家受击
    SFX_SPREAD,      // 散射霰弹
    SFX_HOMING,      // 追踪弹
    SFX_ARC,         // 电弧
    SFX_OVER,        // 结束
    SFX_COUNT
};

// 初始化音频（失败不影响游戏，只是静音）
bool audio_init();
bool audio_ok();

// 触发音效：异步、可叠加、带节流，不会卡住渲染
void audio_play(int id);

// 直接弹一个音（背景音乐/旋律用，不节流）
void audio_note(float hz, int ms, float amp, int wave);

// 立即静音（切换界面用）
void audio_hush();
