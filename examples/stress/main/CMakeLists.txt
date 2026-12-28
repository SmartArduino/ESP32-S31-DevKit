idf_component_register(SRCS "app_main.c" "camera.c"
                            "sd_test.c" "wifi_ap.c" "touch_i2c_probe.c" "touch_i2c_capture.c" "ui_test.c" "stress.c" "stress_camera.c"
                       INCLUDE_DIRS ".")

if(CONFIG_LCD_STRESS_TEST)
    set_source_files_properties(ui_test.c stress_camera.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()
