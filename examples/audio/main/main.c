#include "audio.h"
#include "esp_log.h"
#include "esps31_32_board.h"

void app_main(void)
{
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(esps31_32_i2c_open(&bus));
    ESP_ERROR_CHECK(audio_init(bus));
    ESP_ERROR_CHECK(audio_play_hello());
    ESP_LOGI("audio_example", "%s ES8311 greeting played", ESPS31_32_BOARD_NAME);
#if CONFIG_ESPS31_32_AUDIO_LOOPBACK
    ESP_ERROR_CHECK(audio_loopback_start());
#endif
}
