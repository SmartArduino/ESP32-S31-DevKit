#include "network.hpp"
#include "audio_board.hpp"
#include "Audio.h"
static void radio() {
    static Audio player;
    if (!player.setPinout(AUDIO_BCLK_IO, AUDIO_WS_IO, AUDIO_DOUT_IO, AUDIO_MCLK_IO) || !codec()) {
        Serial.println("I2S/ES8311 failed. Check IO0/1 and codec.");
        return;
    }
    player.setOutputSampleRate(Audio::SR_48000);
    player.forceMono(true);
    int volume = 7;
    player.setVolume(volume);
    for (;;) {
        String url = input("Audio URL (http/https, LF):", 512);
        if (!(url.startsWith("http://") || url.startsWith("https://"))) continue;
        if (!player.connecttohost(url.c_str())) {
            Serial.println("Connection failed.");
            continue;
        }
        Serial.println("+/- volume, x stop");
        bool reported = false;
        while (player.isRunning()) {
            player.loop();
            if (!reported && player.getAudioCurrentTime() >= 1) {
                Serial.printf("Playing %s at %u Hz\n", player.getCodecname(), unsigned(player.getSampleRate()));
                reported = true;
            }
            if (Serial.available()) {
                int key = Serial.read();
                if (key == 'x') break;
                if (key == '+' && volume < 21) ++volume;
                if (key == '-' && volume > 0) --volume;
                player.setVolume(volume);
                Serial.printf("Volume: %d\n", volume);
            }
            delay(1);
        }
        player.stopSong();
    }
}

extern "C" void app_main() {
    initArduino();
    Serial.begin(921600);
    delay(300);
    Serial.printf("ESPS31-32-DevKit PSRAM: %u bytes\n", unsigned(ESP.getPsramSize()));
    connectWifi();
    radio();
}
