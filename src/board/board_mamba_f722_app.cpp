// Board Support: Mamba F722 APP (STM32F722).
//
// Отвечает только за тактирование и пины. Драйверы периферии — в src/drivers/.
// Все назначения (UART/SPI/таймеры/пины/частоты) — в src/blimp_config.h.

#include "board/board.hpp"

#include "blimp_config.h"

#include <stm32f7xx_hal.h>

extern "C" void Error_Handler(void);

namespace {

// Тактирование порта GPIO (по конфигурационным макросам порта).
void gpio_clock_enable(GPIO_TypeDef *port)
{
    if (port == GPIOA) {
        __HAL_RCC_GPIOA_CLK_ENABLE();
    } else if (port == GPIOB) {
        __HAL_RCC_GPIOB_CLK_ENABLE();
    } else if (port == GPIOC) {
        __HAL_RCC_GPIOC_CLK_ENABLE();
    } else if (port == GPIOD) {
        __HAL_RCC_GPIOD_CLK_ENABLE();
    } else if (port == GPIOE) {
        __HAL_RCC_GPIOE_CLK_ENABLE();
    }
}

// Пины UART: TX/RX в альтернативной функции, RX с подтяжкой (idle = 1).
void uart_pins_init(GPIO_TypeDef *tx_port, uint16_t tx_pin, GPIO_TypeDef *rx_port,
                    uint16_t rx_pin, uint8_t af)
{
    gpio_clock_enable(tx_port);
    gpio_clock_enable(rx_port);

    GPIO_InitTypeDef gpio = {};
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = af;

    gpio.Pin = tx_pin;
    HAL_GPIO_Init(tx_port, &gpio);
    gpio.Pin = rx_pin;
    HAL_GPIO_Init(rx_port, &gpio);
}

// Делитель шины APB: ближайший стандартный (1/2/4/8/16), не выше max_hz.
uint32_t apb_prescaler(uint32_t sysclk_hz, uint32_t max_hz)
{
    const uint32_t div = (sysclk_hz + max_hz - 1U) / max_hz;
    if (div <= 1U) {
        return RCC_HCLK_DIV1;
    }
    if (div <= 2U) {
        return RCC_HCLK_DIV2;
    }
    if (div <= 4U) {
        return RCC_HCLK_DIV4;
    }
    if (div <= 8U) {
        return RCC_HCLK_DIV8;
    }
    return RCC_HCLK_DIV16;
}

// Тактирование ядра: BLIMP_HSE_HZ (кварц) -> PLL -> BLIMP_SYSCLK_HZ.
// PLL: VCO-вход 1 МГц (M = HSE/1МГц), P = 2; N подбирается под BLIMP_SYSCLK_HZ.
// Значения — из blimp_config.h; при недостижимой частоте — Error_Handler.
void system_clock_config()
{
    constexpr uint32_t kVcoInHz = 1000000U;   // нормированный вход PLL, Гц
    constexpr uint32_t kPllP = 2U;            // делитель выхода PLL (RCC_PLLP_DIV2)
    constexpr uint32_t kApb1MaxHz = 54000000U;  // предел APB1 (STM32F722)
    constexpr uint32_t kApb2MaxHz = 108000000U; // предел APB2 (STM32F722)

    const uint32_t pllm = (BLIMP_HSE_HZ + kVcoInHz / 2U) / kVcoInHz;
    const uint32_t plln = static_cast<uint32_t>(
        (static_cast<uint64_t>(BLIMP_SYSCLK_HZ) * kPllP * pllm) / BLIMP_HSE_HZ);

    RCC_OscInitTypeDef osc = {};
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = pllm;
    osc.PLL.PLLN = plln;
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = 9;  // 48 МГц для USB (не используется)
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        Error_Handler();
    }

    // 216 МГц — с over-drive (иначе максимум ниже).
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    if (HAL_PWREx_EnableOverDrive() != HAL_OK) {
        Error_Handler();
    }

    RCC_ClkInitTypeDef clk = {};
    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 |
                    RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = apb_prescaler(BLIMP_SYSCLK_HZ, kApb1MaxHz);
    clk.APB2CLKDivider = apb_prescaler(BLIMP_SYSCLK_HZ, kApb2MaxHz);

    // Латентность flash: +30 МГц на wait state при 2.7..3.6 В (7 WS — до 216 МГц).
    const uint32_t latency = (BLIMP_SYSCLK_HZ + 29999999U) / 30000000U - 1U;
    if (latency > 7U) {
        Error_Handler();
    }
    if (HAL_RCC_ClockConfig(&clk, latency) != HAL_OK) {
        Error_Handler();
    }
}

}  // namespace

namespace blimp::board {

void init()
{
    HAL_Init();
    system_clock_config();

    // Пины UART: радиолинк ELRS (MAVLink-режим) и ESP-мост (UWB).
    uart_pins_init(BLIMP_RADIO_UART_TX_PORT, BLIMP_RADIO_UART_TX_PIN,
                   BLIMP_RADIO_UART_RX_PORT, BLIMP_RADIO_UART_RX_PIN,
                   BLIMP_RADIO_UART_AF);
    uart_pins_init(BLIMP_ESP_UART_TX_PORT, BLIMP_ESP_UART_TX_PIN,
                   BLIMP_ESP_UART_RX_PORT, BLIMP_ESP_UART_RX_PIN,
                   BLIMP_ESP_UART_AF);

    // TODO: включить тактирование и сконфигурировать пины по blimp_config.h:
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
