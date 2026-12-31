#include "network.hpp"
// 上游缺少 GPIO_PIN_COUNT 时回退到 49，S31 的 GPIO 编号最高为 61。
#ifndef GPIO_PIN_COUNT
#define GPIO_PIN_COUNT SOC_GPIO_PIN_COUNT
#endif
#include "gpio_viewer.h"
#include "panel.hpp"
static_assert(maxGPIOPins == SOC_GPIO_PIN_COUNT);

extern "C" void app_main() {
    initArduino();
    Serial.begin(921600);
    delay(300);
    Serial.printf("ESPS31-32-DevKit PSRAM: %u bytes\n", unsigned(ESP.getPsramSize()));
    connectWifi();
    static GPIOViewer viewer;
    viewer.setSamplingInterval(100);
    viewer.begin();
    start_panel();
}
