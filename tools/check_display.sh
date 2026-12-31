#!/usr/bin/env bash
# 在主机执行输入测试，再检查三个屏幕应用的 S31 固件。
set -euo pipefail
cd "$(dirname "$0")/.."
test_bin=$(mktemp)
trap 'rm -f "$test_bin"' EXIT
cc -std=c11 tests/display_inputs.c examples/json_panel/main/vendor/cJSON.c \
    examples/qr_display/main/vendor/qrcodegen.c -lm -o "$test_bin"
"$test_bin"
for app in qr_display lvgl_widgets json_panel; do
    (
        cd "examples/$app"
        idf.py --preview build
        info=$(esptool --chip esp32s31 image-info "build/esp32_s31_$app.bin")
        echo "$info"
        grep -Fq 'ESP32-S31' <<<"$info"
        grep -Eq 'Validation hash: .*\(valid\)' <<<"$info"
        echo "$app 验证通过"
    )
done
