#pragma once
#include <Arduino.h>
#include <WiFi.h>
static String input(const char *prompt, size_t limit) {
    Serial.println(prompt);
    static bool afterCR = false;
    String value;
    for (;;) {
        if (!Serial.available()) {
            delay(10);
            continue;
        }
        int c = Serial.read();
        bool skip = afterCR && c == '\n';
        afterCR = c == '\r';
        if (skip) continue;
        if (afterCR || c == '\n') return value;
        if (c == 8 || c == 127) {
            if (value.length()) value.remove(value.length() - 1);
        } else if (c >= 32 && value.length() < limit) {
            value += char(c);
        }
    }
}

static void connectWifi() {
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    while (WiFi.status() != WL_CONNECTED) {
        String ssid = input("Wi-Fi SSID (LF):", 32);
        if (!ssid.length()) continue;
        String password = input("Password (LF, empty for open network):", 64);
        WiFi.begin(ssid.c_str(), password.c_str());
        for (int i = 0; i < 80 && WiFi.status() != WL_CONNECTED; ++i) delay(250);
        if (WiFi.status() != WL_CONNECTED) {
            Serial.println("Connection failed. Retry.");
            WiFi.disconnect();
        }
    }
    Serial.printf("IP: %s\n", WiFi.localIP().toString().c_str());
}
