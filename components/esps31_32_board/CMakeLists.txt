# ESP-IDF 6.1 pulls hal/i2s_ll.h into the LCD GPIO routing header.
idf_component_register(SRCS "touch_bus_window.c" "touch.c" "display.c" "board_io.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2c st7102
                       PRIV_REQUIRES esp_app_format esp_driver_gpio esp_driver_ledc esp_hal_i2s esp_hal_lcd esp_lcd esp_timer esp_rom)
