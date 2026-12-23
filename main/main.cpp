// CoreP4X Jump —— 入口
// 初始化 NVS / 板级外设 / 图形层 / 音频，然后进入 game_run() 主循环。
#include "board.h"
#include "gfx.h"
#include "game.h"
#include "audio.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "jump";

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "CoreP4X Jump booting");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    ESP_ERROR_CHECK(board_init());

    gfx::init(g_panel);
    if (!gfx::fb) {
        ESP_LOGE(TAG, "framebuffer alloc failed");
        return;
    }

    if (!audio_init()) {
        ESP_LOGW(TAG, "audio unavailable, game runs silent");
    }

    game_run();
}
