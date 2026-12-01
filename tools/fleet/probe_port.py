#!/usr/bin/env python3
"""Проверка serial-порта в ИЗОЛИРОВАННОМ процессе (защита от «зомби»-портов).

Зомби-порт — устройство, оставшееся после отвала usbipd: open() на нём уводит
процесс в D-state, из которого его не убить. Поэтому открытие порта всегда
делается в отдельном процессе с жёстким таймаутом: если процесс завис —
родитель просто отбрасывает его и рапортует о зомби.

Запуск:  python3 probe_port.py /dev/ttyACM0
Коды:    0 — порт открылся; 2 — ошибка открытия; 3 — зависание (зомби).
Скрипт автономен (без импорта пакета) и импортирует pyserial лениво.
"""

import sys


def main(argv):
    if len(argv) != 2:
        print("usage: probe_port.py PORT", file=sys.stderr)
        return 1
    port = argv[1]
    try:
        import serial
    except ImportError:
        print("Нужен pyserial: pip install pyserial", file=sys.stderr)
        return 1
    try:
        # DTR/RTS НЕ поднимаем: на ESP32 с автосбросом это перезагрузит узел
        ser = serial.Serial()
        ser.port = port
        ser.dtr = False
        ser.rts = False
        ser.timeout = 0.2
        ser.open()
        ser.close()
    except Exception as e:  # noqa: BLE001 — рапортуем любую ошибку открытия
        print(f"{type(e).__name__}: {e}", file=sys.stderr)
        return 2
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
