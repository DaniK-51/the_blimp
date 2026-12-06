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

// Диагностическая индикация LED0 (PC15): моргает count раз — видно, на какой
// стадии инициализации находится или упала прошивка.
void led_blink(uint32_t count);

// Пины SPI IMU (SCK/MISO/MOSI — AF, CS — GPIO выход) по blimp_config.h.
void imu_spi_pins_init();

// Пины моторов (DShot ×4, GPIO выход, HIGH speed) по blimp_config.h.
void dshot_pins_init();

// Перекинуть состояние LED0 (heartbeat в основном цикле).
void led_toggle();

// Установить состояние LED0 (индикатор арма: горит = вооружён).
void led_set(bool on);

// Маркер стадии выполнения (диагностика зависаний): пишется в .noinit,
// после сброса по IWDG попадает в scratch-сектор flash (см. boot_test.sh).
// Коды: 10 — цикл стартует, 11 — начало итерации, 12 — перед телеметрией,
// 13 — после radio write, 14 — итерация завершена.
void diag_stage(uint32_t stage);

// Покормить сторожевой таймер IWDG (только после ПОЛНОЙ итерации цикла:
// зависание в любой точке -> сброс -> аварийный выход в DFU).
void watchdog_kick();

// Диагностика USB-стека (.noinit; заполняется драйвером usb_cdc_stm32):
//   [0] магия 0x55534201 (пишется в UsbCdc::init — без неё данные мусор)
//   [1] счётчики (байты, насыщающиеся до 255): IRQ / SETUP / DataIn / DataOut
//   [2] счётчики (байты): Reset(ENUMDNE) / Stall EP0 / — / —
//   [3] последний GINTSTS на входе в OTG_FS_IRQHandler, [4] GINTMSK
// При каждом старте копируется в scratch-сектор (boot_test.sh --fault).
extern volatile uint32_t g_usb_diag[5];

}  // namespace blimp::board
