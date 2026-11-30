#!/usr/bin/env bash
# Заливка прошивки по USB (STM32 DFU).
#   ./tools/flash.sh [file.bin]   # по умолчанию build-fw/blimp_fc.bin
#
# Плата должна быть в DFU-режиме: удерживать BOOT при подключении USB,
# либо (когда будет наша прошивка) — команда reboot-to-bootloader.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${1:-$ROOT/build-fw/blimp_fc.bin}"

command -v dfu-util >/dev/null || { echo "Нужен dfu-util: sudo apt install dfu-util"; exit 1; }
[ -f "$BIN" ] || { echo "Нет $BIN — соберите прошивку (cmake + toolchain)"; exit 1; }

if ! dfu-util -l 2>/dev/null | grep -q "Found DFU"; then
    echo "DFU-устройство не найдено."
    echo "Войти в DFU: удерживать BOOT на плате и подключить USB (или reboot-to-bootloader)."
    exit 1
fi

dfu-util -a 0 -s 0x08000000:leave -D "$BIN"
echo "OK: прошито из $BIN"
