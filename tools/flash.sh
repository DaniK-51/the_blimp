#!/usr/bin/env bash
# Заливка прошивки в FC по USB (STM32 DFU) — одна команда.
#
#   ./tools/flash.sh [file.bin]      # по умолчанию build-fw/blimp_fc.bin
#
# Сценарий:
#   1) Если плата в DFU — сразу прошиваем.
#   2) Если работает НАША прошивка (blimp_fc) — USB CDC (0483:5740, "Blimp FC"):
#      шлём MAVLink MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN (param1=3) — прошивка
#      сама уходит в системный bootloader (USB DFU). Кнопки не нужны.
#   3) Если работает Betaflight — командуем ему 'bl' (reboot to bootloader).
#   4) Если ни то, ни другое — печатаем, как войти в DFU кнопкой BOOT.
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

# Программный вход в DFU нашей прошивкой (blimp_fc, USB CDC): MAVLink-команда
# MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN (246) c param1=3 ("reboot and stay in
# bootloader"). Кадр MAVLink1 собирается руками (CRC_EXTRA COMMAND_LONG = 152).
send_blimp_reboot() {
    python3 - <<'PYEOF'
import struct, sys, time
from serial.tools import list_ports

def x25(data, crc=0xFFFF):
    for b in data:
        tmp = b ^ (crc & 0xFF)
        tmp ^= (tmp << 4) & 0xFF
        crc = ((crc >> 8) ^ (tmp << 8) ^ (tmp << 3) ^ (tmp >> 4)) & 0xFFFF
    return crc

port = next((p.device for p in list_ports.comports()
             if (p.vid == 0x0483 and p.pid == 0x5740) or "Blimp" in (p.product or "")
             or "Blimp" in (p.description or "")), None)
if not port:
    raise SystemExit(1)

# COMMAND_LONG: param1=3 (bootloader), target_system=1 (BLIMP_SYSID), compid=0.
payload = struct.pack("<fffffffHBBB", 3.0, 0, 0, 0, 0, 0, 0, 246, 1, 0, 0)
header = struct.pack("<BBBBBB", 0xFE, len(payload), 0, 255, 190, 76)
crc = x25(header[1:] + payload + bytes([152]))  # crc_extra COMMAND_LONG

s = serial.Serial(port, 115200, timeout=0.5)
s.write(header + payload + struct.pack("<H", crc))
time.sleep(0.5)
s.close()
print("MAVLink reboot-to-bootloader отправлен в", port)
PYEOF
}

# Запасной путь для Betaflight: CLI-команда 'bl'.
send_betaflight_bl() {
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
}

if ! dfu_list; then
    echo "DFU не найден. Пробую программный вход в DFU..."
    if send_blimp_reboot; then
        echo "blimp_fc уходит в bootloader..."
    else
        echo "Наш USB CDC порт не найден — пробую Betaflight 'bl'..."
        send_betaflight_bl
    fi
    for _ in 1 2 3 4 5 6; do
        sleep 2
        dfu_list && break
    done
fi

if ! dfu_list; then
    echo "DFU так и не появился."
    echo "Войдите в DFU вручную: удерживать BOOT на плате при подключении USB."
    exit 1
fi

echo "DFU найден, прошиваю $BIN ..."
run_dfu() { "$DFU_UTIL" -a 0 -s 0x08000000:leave -D "$BIN"; }

if ! run_dfu; then
    echo "Нет доступа к USB (LIBUSB_ERROR_ACCESS) — повторяю от root..."
    wsl.exe -u root -e "$DFU_UTIL" -a 0 -s 0x08000000:leave -D "$BIN"
fi
echo "OK: прошито. Плата перезагрузилась в новую прошивку."
