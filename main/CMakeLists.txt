idf_component_register(
    SRCS "main.cpp" "board.cpp" "gfx.cpp" "game.cpp" "font.cpp" "audio.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_lcd esp_lcd_touch esp_lcd_touch_cst3xx esp_lcd_st7102 M5IOE1 M5PM1
             esp_driver_i2c esp_driver_gpio esp_driver_i2s esp_timer nvs_flash
)
