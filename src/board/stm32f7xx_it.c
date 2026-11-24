/* Прерывания STM32F722. Пока — только SysTick для HAL_GetTick. */

#include <stm32f7xx_hal.h>

void SysTick_Handler(void)
{
    HAL_IncTick();
}
