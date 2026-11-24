// Board Support: Mamba F722 APP (STM32F722).
//
// Отвечает только за тактирование и пины. Драйверы периферии — в src/drivers/.
// Все назначения (UART/SPI/таймеры/пины/частоты) — в src/blimp_config.h.

#include "board/board.hpp"

#include "blimp_config.h"

#include <stm32f7xx_hal.h>

namespace {

// Тактирование ядра: BLIMP_HSE_HZ (кварц) -> PLL -> BLIMP_SYSCLK_HZ.
// TODO: реализовать полноценный RCC_Config (PLL M/N/P, латентность flash)
// по фактической плате; значения берутся из blimp_config.h.
void system_clock_config()
{
    // Пока — работа от HSI (16 МГц) после сброса. Для боевой прошивки
    // обязателен полноценный RCC_Config с PLL на BLIMP_SYSCLK_HZ.
    (void)BLIMP_HSE_HZ;
    (void)BLIMP_SYSCLK_HZ;
}

}  // namespace

namespace blimp::board {

void init()
{
    HAL_Init();
    system_clock_config();

    // TODO: включить тактирование и сконфигурировать пины по blimp_config.h:
    //   BLIMP_ESP_UART_* (мост UWB), BLIMP_CRSF_UART_* (ELRS),
    //   BLIMP_IMU_SPI_* (IMU), BLIMP_DSHOT_* (моторы), BLIMP_BATT_ADC_* (батарея).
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
