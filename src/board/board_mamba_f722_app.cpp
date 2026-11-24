// Board Support: Mamba F722 APP (STM32F722).
//
// Отвечает только за тактирование и пины. Драйверы периферии — в src/drivers/.

#include "board/board.hpp"

#include <stm32f7xx_hal.h>

namespace {

// TODO: сверить с фактической схемой платы Mamba F722 APP
// (кварц HSE, делители PLL, частота ядра 216 МГц).
void system_clock_config()
{
    // Пока — работа от HSI (16 МГц) после сброса. Для боевой прошивки
    // обязателен полноценный RCC_Config с PLL на максимальную частоту.
}

}  // namespace

namespace blimp::board {

void init()
{
    HAL_Init();
    system_clock_config();

    // TODO: включить тактирование и сконфигурировать пины по факту:
    //   UART для ESP-моста, UART для CRSF (ELRS), SPI для IMU,
    //   таймеры/DMA для DShot, ADC для батареи.
}

}  // namespace blimp::board

extern "C" {

void Error_Handler()
{
    __disable_irq();
    while (true) {
    }
}

}  // extern "C"
