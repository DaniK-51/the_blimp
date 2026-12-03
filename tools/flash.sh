#!/usr/bin/env bash
# Заливка прошивки в FC по USB (STM32 DFU) — одна команда.
#
#   ./tools/flash.sh [file.bin]      # по умолчанию build-fw/blimp_fc.bin
#
# Сценарий:
#   1) Если плата в DFU — сразу прошиваем.
#   2) Если работает Betaflight — автоматически командуем ему 'bl' (reboot to bootloader).
#   3) Если ни то, ни другое — печатаем, как войти в DFU кнопкой BOOT.
#
# Права на USB: udev-правило /etc/udev/rules.d/50-stm32dfu.rules (см. docs);
# запасной путь — wsl.exe -u root (WSL2).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${1:-$ROOT/build-fw/blimp_fc.bin}"
DFU_UTIL="${DFU_UTIL:-/home/daniyar/dfu-util/extracted/usr/bin/dfu-util}"

[ -f "$BIN" ] || { echo "Нет $BIN — соберите прошивку (cmake -B build-fw ... && cmake --build build-fw)"; exit 1; }
[ -x "$DFU_UTIL" ] || { echo "Нет dfu-util: $DFU_UTIL (apt-get download dfu-util && dpkg-deb -x ...)"; exit 1; }

dfu_list() { "$DFU_UTIL" -l 2>/dev/null | grep -q "0483:df11"; }

if ! dfu_list; then
    echo "DFU не найден. Пробую отправить 'bl' в Betaflight..."
    python3 - <<'PYEOF' || true
import serial, time
from serial.tools import list_ports
fc = next((p.device for p in list_ports.comports() if "Betaflight" in (p.description or "")), None)
if not fc:
    raise SystemExit(1)
s = serial.Serial(fc, 115200, timeout=0.5)
s.write(b"\r\n"); time.sleep(0.2); s.write(b"#\r\n"); time.sleep(0.5); s.read(2048)
s.write(b"bl\r\n"); time.sleep(1.0); s.close()
print("команда 'bl' отправлена в", fc)
PYEOF
    for _ in 1 2 3 4 5 6; do
        sleep 2
        dfu_list && break
    done
fi

if ! dfu_list; then
    echo "DFU так и не появился."
    echo "Войдите в DFU вручную: удерживать BOOT на плате при подключении USB."
    echo "(Если это наша прошивка — Betaflight нет, только кнопка.)"
    exit 1
fi

echo "DFU найден, прошиваю $BIN ..."
run_dfu() { "$DFU_UTIL" -a 0 -s 0x08000000:leave -D "$BIN"; }

if ! run_dfu; then
    echo "Нет доступа к USB (LIBUSB_ERROR_ACCESS) — повторяю от root..."
    wsl.exe -u root -e "$DFU_UTIL" -a 0 -s 0x08000000:leave -D "$BIN"
fi
echo "OK: прошито. Плата перезагрузилась в новую прошивку."
