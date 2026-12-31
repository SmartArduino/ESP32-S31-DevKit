#!/usr/bin/env bash
# 分别构建三个应用，检查芯片、镜像校验值和功能隔离。
set -euo pipefail
cd "$(dirname "$0")/.."
python3 tools/setup_network.py
apps=(gpio_viewer web_camera web_radio)
symbols=('GPIOViewer::begin(' 'esp_camera_init' 'Audio::connecttohost(')
for i in "${!apps[@]}"; do
    app=${apps[i]}
    (
        cd "examples/$app"
        idf.py --preview build
        base="build/esps31_32_$app"
        info=$(esptool --chip esp32s31 image-info "$base.bin")
        echo "$info"
        grep -Fq 'ESP32-S31' <<<"$info"
        grep -Eq 'Validation hash: .*\(valid\)' <<<"$info"
        names=$(riscv32-esp-elf-nm -C --defined-only "$base.elf")
        for j in "${!symbols[@]}"; do
            if grep -Fq "${symbols[j]}" <<<"$names"; then
                [[ $j == "$i" ]] || { echo "$app 意外包含 ${symbols[j]}"; exit 1; }
            elif [[ $j == "$i" ]]; then
                echo "$app 缺少 ${symbols[j]}"
                exit 1
            fi
        done
        echo "$app 验证通过"
    )
done
