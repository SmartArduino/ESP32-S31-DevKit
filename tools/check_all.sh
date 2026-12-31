#!/usr/bin/env bash
# 仅构建和检查固件，不访问串口。首次运行需要联网获取依赖。
set -euo pipefail
cd "$(dirname "$0")/.."
./tools/check_display.sh
./tools/check_network.sh
for app in audio ble bluetooth_classic camera lcd_lvgl sdcard stress wifi; do
    (
        cd "examples/$app"
        idf.py --preview build
        info=$(esptool --chip esp32s31 image-info "build/esps31_32_$app.bin")
        grep -Fq 'ESP32-S31' <<<"$info"
        grep -Eq 'Validation hash: .*\(valid\)' <<<"$info"
        echo "$app 验证通过"
    )
done
