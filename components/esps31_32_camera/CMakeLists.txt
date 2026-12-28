idf_component_register(SRCS "gc2145_preview.c"
                       INCLUDE_DIRS "."
                       REQUIRES esps31_32_board esp_driver_cam
                       PRIV_REQUIRES esp_driver_gpio esp_mm)
