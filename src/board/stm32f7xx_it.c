/* Прерывания STM32F722: SysTick для HAL_GetTick + UART (драйвер uart_stm32). */

#include <stm32f7xx_hal.h>

void SysTick_Handler(void)
{
    HAL_IncTick();
}

/* UART: обработчики шлют прерывание в драйвер (src/drivers/uart_stm32.cpp),
 * который диспетчеризует его по своему экземпляру. Покрыты все UART-блоки
 * STM32F722 — конкретный блок задаётся в blimp_config.h (BLIMP_*_UART). */

extern void blimp_uart_irq(USART_TypeDef *uart);

void USART1_IRQHandler(void) { blimp_uart_irq(USART1); }
void USART2_IRQHandler(void) { blimp_uart_irq(USART2); }
void USART3_IRQHandler(void) { blimp_uart_irq(USART3); }
void UART4_IRQHandler(void) { blimp_uart_irq(UART4); }
void UART5_IRQHandler(void) { blimp_uart_irq(UART5); }
void USART6_IRQHandler(void) { blimp_uart_irq(USART6); }
void UART7_IRQHandler(void) { blimp_uart_irq(UART7); }
void UART8_IRQHandler(void) { blimp_uart_irq(UART8); }

/* USB OTG FS: в драйвер USB CDC (src/drivers/usb_cdc_stm32.cpp). */

extern void blimp_usb_irq(void);

void OTG_FS_IRQHandler(void) { blimp_usb_irq(); }

/* Fault-исключения -> аварийный самодиагноз (board): регистры сбоя в
 * scratch-сектор flash + уход в DFU; kind кодируется моргами LED0. */
void Error_Handler(void);
void blimp_fault(uint32_t kind);  /* extern "C" в board, [[noreturn]] */

void HardFault_Handler(void) { blimp_fault(1); }
void MemManage_Handler(void) { blimp_fault(2); }
void BusFault_Handler(void) { blimp_fault(3); }
void UsageFault_Handler(void) { blimp_fault(4); }
