// Board Support: Mamba F722 APP (STM32F722).
//
// Отвечает только за тактирование и пины. Драйверы периферии — в src/drivers/.
// Все назначения (UART/SPI/таймеры/пины/частоты) — в src/blimp_config.h.

#include "board/board.hpp"

#include "blimp_config.h"

#include <stm32f7xx_hal.h>

extern "C" void Error_Handler(void);

namespace {

// Магия «после сброса — в ROM-bootloader (USB DFU)». Живёт в .noinit
// (см. stm32f722_flash.ld): не обнуляется startup-кодом и переживает
// NVIC_SystemReset. Два слова с инверсией — от случайного совпадения
// в RAM после включения питания.
__attribute__((section(".noinit"))) volatile uint32_t g_boot_magic_a;
__attribute__((section(".noinit"))) volatile uint32_t g_boot_magic_b;

constexpr uint32_t kBootMagicA = 0x424C4944UL;  // "BLID"
constexpr uint32_t kBootMagicB = ~kBootMagicA;

// Системная память STM32F722 (ROM-bootloader, AN2606): вектор стека и
// вектор сброса. Как в Betaflight system_stm32f7xx.c для F7.
constexpr uint32_t kSysMemBase = 0x1FF00000UL;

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
// PLLQ = 9 -> ровно 48 МГц для USB OTG FS (нужно USB CDC).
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
    osc.PLL.PLLQ = 9;  // 48 МГц для USB OTG FS (USB CDC)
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

// Мигание LED0 (PC15, по Betaflight MAMBAF722_2022B) в Error_Handler:
// вечный цикл оставляем только когда ничего больше не работает, но хотя бы
// видимо, что МК жив и где-то упал (см. tools/bench.py / осциллограф/глаза).
void error_led_init()
{
    gpio_clock_enable(GPIOC);
    GPIO_InitTypeDef gpio = {};
    gpio.Pin = GPIO_PIN_15;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC, &gpio);
}

// Переход в ROM-bootloader (USB DFU): MSP из вектора стека системной памяти,
// прыжок на вектор сброса. Вызывается на «чистом» МК (только после сброса,
// до инициализации периферии).
[[noreturn]] void jump_to_system_bootloader()
{
    __disable_irq();
    SysTick->CTRL = 0;
    SysTick->LOAD = 0;
    SysTick->VAL = 0;

    const uint32_t sp = *reinterpret_cast<const uint32_t *>(kSysMemBase);
    const uint32_t rv = *reinterpret_cast<const uint32_t *>(kSysMemBase + 4U);
    __set_MSP(sp);
    reinterpret_cast<void (*)()>(rv)();
    while (true) {
    }
}

}  // namespace

namespace blimp::board {

void init()
{
    // Отложенный вход в DFU (запрошен до прошлого сброса): прыгаем до HAL_Init.
    if (g_boot_magic_a == kBootMagicA && g_boot_magic_b == kBootMagicB) {
        g_boot_magic_a = 0;
        g_boot_magic_b = 0;
        jump_to_system_bootloader();
    }

    HAL_Init();
    system_clock_config();

    // Пины UART: радиолинк ELRS (MAVLink-режим) и ESP-мост (UWB).
    uart_pins_init(BLIMP_RADIO_UART_TX_PORT, BLIMP_RADIO_UART_TX_PIN,
                   BLIMP_RADIO_UART_RX_PORT, BLIMP_RADIO_UART_RX_PIN,
                   BLIMP_RADIO_UART_AF);
    uart_pins_init(BLIMP_ESP_UART_TX_PORT, BLIMP_ESP_UART_TX_PIN,
                   BLIMP_ESP_UART_RX_PORT, BLIMP_ESP_UART_RX_PIN,
                   BLIMP_ESP_UART_AF);

    // USB OTG FS: DM/DP в AF (такты и периферия — в драйвере usb_cdc_stm32).
    uart_pins_init(BLIMP_USB_DM_PORT, BLIMP_USB_DM_PIN, BLIMP_USB_DP_PORT,
                   BLIMP_USB_DP_PIN, BLIMP_USB_AF);

    // TODO: включить тактирование и сконфигурировать пины по blimp_config.h:
    //   BLIMP_IMU_SPI_* (IMU), BLIMP_DSHOT_* (моторы), BLIMP_BATT_ADC_* (батарея).
}

void reboot()
{
    __disable_irq();
    NVIC_SystemReset();
    while (true) {
    }
}

void reboot_to_bootloader()
{
    g_boot_magic_a = kBootMagicA;
    g_boot_magic_b = kBootMagicB;
    __DSB();
    reboot();
}

}  // namespace blimp::board

extern "C" {

void Error_Handler()
{
    __disable_irq();
    error_led_init();
    while (true) {
        HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_15);
        // busy-wait ~100 мс (SysTick может быть не настроен): тактирование
        // могло упасть — HAL_Delay здесь ненадёжен.
        for (volatile uint32_t i = 0; i < 100U * 6000U;) {
            i = i + 1;
        }
    }
}

}  // extern "C"
