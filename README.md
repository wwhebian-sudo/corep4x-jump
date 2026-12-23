# CoreP4X Jump · 跳一跳

等距视角的跳一跳，跑在 **ESP32-P4** 掌上设备上。

480×480 全屏，按住蓄力、松手起跳。蓄力曲线是为了这首摸屏专门调的——蓄力时间拉到 1.35 秒，就为了让落点精度够细，能瞄准方块中心那个白圈。没有一个图片、音频资源文件，方块、小人、唱片、时钟全是代码画出来的。

![游戏画面](docs/screenshots/01-gameplay.png)

## 硬件

| 项目 | 配置 |
| --- | --- |
| 主控 | ESP32-P4，双核 400 MHz，PSRAM 200 MHz（HEX 模式） |
| Flash | 16 MB，DIO / 80 MHz |
| 屏幕 | 480×480 MIPI-DSI，ST7102 驱动 |
| 触摸 | CST3xx 电容触摸，I2C：SDA=GPIO11，SCL=GPIO9 |
| IO 扩展 | M5IOE1（屏复位、背光、电源使能、功放使能） |
| 电源管理 | M5PM1 @ 0x6E |
| 音频 | ES8311 + I2S 标准模式，16 kHz，MCLK=2 / BCLK=6 / WS=4 / DOUT=3 |
| 参考机型 | M5Stack CoreP4X |

> 屏驱动、触摸驱动、IO 扩展、PMIC 四套驱动已随仓库提供（见 `components/`），clone 即可离线编译。

## 玩法

| 操作 | 效果 |
| --- | --- |
| 按住屏幕 | 蓄力，按得越久跳得越远 |
| 松手 | 起跳 |
| 落稳后再按住 | 蓄力下一跳 |
| 游戏结束后点一下 | 重开 |

- **蓄力满 1.35 秒**，对应跳跃距离 **0.55 ~ 3.55 格**。蓄力时间故意拉长，为的是让精度够细。
- **Perfect**：踩中目标块中心的白圈，连击累加。白圈在蓄力阶段就一直亮着，方便对时机。
- **难度递增**：方块间距 = `1.70 + 随机 × (0.55 + min(分数 × 0.018, 0.60))` 格，分数越高间距抖动越大。
- **前 6 块**固定是普通方块，之后约 **14%** 概率出特殊方块。

## 方块类型

| 类型 | 说明 |
| --- | --- |
| 普通方块 | 白色立方体，踩中得分 |
| 彩蛋方块 | 四种加分类型，顶面有手绘图标 |
| 时钟方块 | 约 2% 概率，不加分，表盘显示本局已经玩了多久 |

彩蛋和时钟的顶面图标都是运行时画出来的：黑胶唱片是同心椭圆加一圈旋转走向线、金色中心标签；时钟是表盘刻度加实时指针。

## 编译与烧录

需要 **ESP-IDF v6.1**（`main/idf_component.yml` 声明 `idf: ">=6.0"`）。

```bash
# 1. 进入 ESP-IDF 环境（Windows 用开始菜单里的 "ESP-IDF PowerShell"）
cd corep4x-jump

# 2. 设定目标芯片
idf.py set-target esp32p4

# 3. 编译（首次需联网，自动拉取 esp_lcd_touch 等组件）
idf.py build

# 4. 烧录并看日志（COM3 换成你的串口）
idf.py -p COM3 flash monitor
```

只想玩不想编译的，用 esptool 把 Releases 里的 `*-full.bin` 整片烧到 `0x0`：

```bash
esptool.py -p COM3 -b 921600 write_flash 0x0 CoreP4X-Jump-v1.1.0-full.bin
```

## 目录结构

```
corep4x-jump/
├── main/
│   ├── main.cpp          # 入口：NVS → 板级 → 图形 → 音频 → 主循环
│   ├── game.cpp          # 游戏本体：状态机、等距投影、方块、特效（1037 行）
│   ├── gfx.cpp / gfx.h   # 条带渲染器，draw_bitmap 推屏
│   ├── font.cpp / .h     # 手写点阵字体
│   ├── audio.cpp / .h    # ES8311 + I2S 实时软件混音器
│   └── board.cpp / .h    # 板级初始化：I2C、IO 扩展、屏、触摸
├── components/           # 四套外设驱动（来源与许可见下表）
├── docs/screenshots/     # 截图与封面
├── partitions.csv        # nvs 0x6000 @0xa000, factory 0x300000 @0x10000
└── sdkconfig.defaults
```

## 技术实现

**状态机**：`READY → CHARGE → FLY → FALL → OVER`。蓄力时按 `esp_timer` 的实际时长换算起跳距离，不依赖帧率；落点判定用投影坐标，不是屏幕像素，所以斜着跳也不会偏。

**等距投影**：所有方块是同一个立方体在屏幕上的投影。顶面画图标，两个侧面做明暗，落地时按高度画影子——影子大小随跳跃高度变化。

**渲染**：没有整屏 framebuffer。`gfx` 分配一条放在内部 SRAM 的条带缓冲（480 × 240 × 2 ≈ 230 KB），一屏分 2 段绘制、分 2 次推给 DSI，比整屏推送省一半 DMA 启动开销。像素随机读写不进 PSRAM。

**取截图**：`game.cpp` 顶部有个 `DUMP_FB_ONCE` 开关（默认 0）。改成 1 之后，运行到第 440 帧会把当前画面降采样成 2×2 再 Base64 编码、从串口打出来，配合一个十几行的 Python 脚本就能还原成 PNG。仓库里的游戏截图就是这么取的。

**音频**：`audio.cpp` 是跑在 I2S 上的实时软件混音器，16 kHz 单声道，起跳、落地、Perfect、破纪录的音效全部当场合成。

## 移植到别的板子

1. `main/board.cpp` —— 换屏驱动、触摸驱动、IO 扩展引脚、I2C 引脚。
2. `main/game.cpp` 与 `gfx.h` 里的 480 分辨率常量 —— 改尺寸，同时调方块投影比例和 HUD 位置。

不需要 IO 扩展和 PMIC 的板子，可以删掉 `components/M5IOE1`、`components/M5PM1`，在 `board.cpp` 里改成直接拉 GPIO。

## 已知限制

- **最高分只存在内存里**，重启归零（没写 NVS）。想加的话在 `game.cpp` 的 `score > best` 处调用 `nvs_set_i32` 即可。
- 分辨率和布局按 480×480 写死，换屏要手工调常量。
- 没有关卡概念，分数无限涨、间距无限变大，属于无尽模式。

## 第三方组件

| 组件 | 来源 | 许可 |
| --- | --- | --- |
| `esp_lcd_st7102` | [espressif/esp-iot-solution](https://github.com/espressif/esp-iot-solution)（components/display/lcd/esp_lcd_st7102） | Apache-2.0（见 `license.txt`） |
| `esp_lcd_touch_cst3xx` | CST3xx 触摸驱动，含 CST3530 固件升级子模块 | Apache-2.0（见 `license.txt`） |
| `M5IOE1` | [m5stack/M5IOE1](https://github.com/m5stack/M5IOE1) | MIT |
| `M5PM1` | [m5stack/M5PM1](https://github.com/m5stack/M5PM1) | MIT |
| `esp_lcd_touch` | [espressif/esp-bsp](https://components.espressif.com/) | Apache-2.0，构建时由组件管理器拉取 |

这几套驱动均为原样引入，未做修改；版权归各自作者所有。

## 许可

本项目代码以 **MIT** 许可发布，见 [LICENSE](LICENSE)。

玩法与画面均为原创实现，未使用任何商业游戏的素材、名称或美术资源。
