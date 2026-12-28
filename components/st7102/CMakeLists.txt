idf_component_register(SRCS "st7102.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio
                       PRIV_REQUIRES esp_lcd esp_timer esp_rom)
