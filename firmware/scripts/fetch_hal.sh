#!/usr/bin/env bash
# Скачивает STM32CubeF7 (только каталог Drivers/) в third_party/STM32CubeF7.
# Нужен для кросс-сборки прошивки (HAL + CMSIS + startup). В git не коммитится.
set -euo pipefail

cd "$(dirname "$0")/.."
DEST="third_party/STM32CubeF7"

if [ -d "$DEST/Drivers" ]; then
    echo "STM32CubeF7 уже скачан: $DEST"
    exit 0
fi

echo "Клонирую STM32CubeF7 (sparse, только Drivers/) в $DEST ..."
git clone --depth 1 --filter=blob:none --sparse \
    https://github.com/STMicroelectronics/STM32CubeF7.git "$DEST"
git -C "$DEST" sparse-checkout set Drivers

echo "Готово: $DEST/Drivers"
