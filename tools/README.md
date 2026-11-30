# Bench-обвязка: работа с реальным железом

Инструменты для стенда (полётник + припаянный ELRS-приёмник) — чтобы агент мог
сам собирать, заливать и проверять прошивку без рук.

## 0. Разовое: подключить USB-железо к WSL

Эта машина — WSL2, USB по умолчанию виден только Windows. Чтобы плата появилась
в `/dev/ttyACM*` внутри WSL, на **Windows** (PowerShell от администратора):

```powershell
winget install --exact dorssel.usbipd-win     # один раз
usbipd list                                  # найти плату (STM32 BOOTLOADER / Betaflight STM32 VCP)
usbipd bind --busid <X-Y>                    # один раз на устройство
usbipd attach --wsl --busid <X-Y>            # после каждого переподключения
```

После `attach` в WSL появляется `/dev/ttyACM0` (или `/dev/ttyUSB0` для USB-UART).

**Важно:** при каждом ребуте/перепрошивке FC usbipd-сессия отваливается —
переподключать: `./tools/attach_usb.sh` (или `usbipd.exe attach --wsl --busid <X-Y>`
самостоятельно). Скрипт покрывает оба устройства (FC 1-2, пульт 1-7).

Проверить:

```bash
python3 tools/bench.py ports
```

## 1. Определить, что на плате сейчас

```bash
python3 tools/bench.py identify
```

Вердикты: `DFU` (пустой/бутлоаддер — сразу заливаем нашу), `Betaflight`
(CLI отвечает — можно проверить приёмник его средствами), `MAVLink` (наша/чужая
прошивка говорит), `Тишина`.

## 2. Залить прошивку

```bash
sudo apt install dfu-util          # один раз (нужен пароль sudo)
cmake -B build-fw -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-none-eabi.cmake
cmake --build build-fw             # -> build-fw/blimp_fc.bin
./tools/flash.sh
```

Вход в DFU: удерживать BOOT на плате при подключении USB. Когда появится наша
прошивка — вместо этого будет MAVLink-команда reboot-to-bootloader.

## 3. Отладка

```bash
python3 tools/bench.py listen /dev/ttyACM0 --s 5   # сырые байты / MAVLink / CRSF
```

Диагностика приёмника на Betaflight: `serialpassthrough` UART1 -> USB
(готовая команда: `python3 tools/bench.py rx-sniff`). Если на UART1 тишина —
проблема не в софте: проверить линк/пайку (см. чек-лист в tools/README).
После passthrough — перезагрузка платы (переткнуть USB).

## 4. Пульт с backpack (диагностика)

Backpack **не входит** в архитектуру полёта (ADR-0003), но на стенде пригоден как
дополнительный диагностический канал: backpack поднимает Wi-Fi AP
(`ExpressLRS TX Backpack XXXXXX`, пароль `expresslrs`) и шлёт MAVLink на UDP 14550.
Подключить можно позже для сквозной проверки «пульт → приёмник → FC».

## Техника безопасности стенда

- Моторы: на стенде без пропеллеров; в прошивке bench-режима арминг отключён.
- Питание: USB достаточно для логики; силовую цепь (АКБ/ESC) не подключать без нужды.
