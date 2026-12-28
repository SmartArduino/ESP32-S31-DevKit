idf_component_register(SRCS "audio.c"
                       INCLUDE_DIRS "."
                       EMBED_FILES "sample/hello_16k_mono.pcm"
                       REQUIRES esps31_32_board
                       PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_timer)
if(CONFIG_LCD_STRESS_AUDIO)
    target_sources(${COMPONENT_LIB} PRIVATE "stress_music.c")
endif()
