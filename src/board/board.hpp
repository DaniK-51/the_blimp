#pragma once

#include <cstdint>

namespace blimp::board {

// Тактирование, пины и базовая инициализация платы Mamba F722 APP.
//
// Если до сброса был запрошен вход в bootloader (reboot_to_bootloader) —
// init() сам перепрыгивает в системный ROM-bootloader (USB DFU) и не
// возвращается. Вызывать ПЕРВЫМ до любой другой инициализации.
void init();

// Мгновенный программный сброс (NVIC_SystemReset).
[[noreturn]] void reboot();

// Программный вход в системный bootloader STM32 (USB DFU) без кнопок:
// ставит флаг-магию (живёт в .noinit, переживает сброс) и сбрасывает МК.
// После сброса init() видит магию и прыгает в ROM-bootloader; далее —
// dfu-util (см. tools/flash.sh).
[[noreturn]] void reboot_to_bootloader();

}  // namespace blimp::board
