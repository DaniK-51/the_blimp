#!/usr/bin/env bash
# Скачивает STM32CubeF7 (только каталог Drivers/) в third_party/STM32CubeF7.
# Нужен для кросс-сборки прошивки (HAL + CMSIS + startup). В git не коммитится.
# Версия зафиксирована (пин) — сборка воспроизводима независимо от master.
set -euo pipefail

CUBE_TAG="v1.18.0"

cd "$(dirname "$0")/.."
DEST="third_party/STM32CubeF7"

if [ -d "$DEST/Drivers" ]; then
    echo "STM32CubeF7 уже скачан: $DEST"
    exit 0
fi

echo "Клонирую STM32CubeF7 $CUBE_TAG (sparse, только Drivers/) в $DEST ..."
git clone --depth 1 --branch "$CUBE_TAG" --filter=blob:none --sparse \
    https://github.com/STMicroelectronics/STM32CubeF7.git "$DEST"
git -C "$DEST" sparse-checkout set Drivers

echo "Готово: $DEST/Drivers"
