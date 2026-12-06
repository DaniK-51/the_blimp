// Board Support: Mamba F722 APP (STM32F722).
//
// Отвечает только за тактирование и пины. Драйверы периферии — в src/drivers/.
// Все назначения (UART/SPI/таймеры/пины/частоты) — в src/blimp_config.h.

#include "board/board.hpp"

#include "board/boot_diag.hpp"
#include "board/diag_kind.h"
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


}  // namespace


namespace {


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

// Пины USB OTG FS: DM/DP в AF, БЕЗ подтяжек — как в эталонном примере
// STM32CubeF7 CDC (usbd_conf.c: GPIO_NOPULL): подтяжку D+ при подключении
// делает сама USB PHY, GPIO_PULLUP здесь только мешает шине.
void usb_pins_init(GPIO_TypeDef *dm_port, uint16_t dm_pin, GPIO_TypeDef *dp_port,
                   uint16_t dp_pin, uint8_t af)
{
    gpio_clock_enable(dm_port);
    gpio_clock_enable(dp_port);

    GPIO_InitTypeDef gpio = {};
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = af;

    gpio.Pin = dm_pin;
    HAL_GPIO_Init(dm_port, &gpio);
    gpio.Pin = dp_pin;
    HAL_GPIO_Init(dp_port, &gpio);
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

// Перевод часов в «чистое» состояние: SYSCLK := HSI, PLL и HSE выключены.
// Нужно (а) перед настройкой PLL (HAL_RCC_OscConfig отказывается её
// перенастраивать, пока PLL — источник SYSCLK — «грязный» старт после Go из
// ROM-DFU, AN2606) и (б) перед прыжком в system memory (AN2606 §4.1).
// false — часы не стабилизировались в отведённый предел ожиданий.
bool clocks_to_hsi()
{
    __HAL_RCC_HSI_ENABLE();
    for (uint32_t i = 0; __HAL_RCC_GET_FLAG(RCC_FLAG_HSIRDY) == RESET; ++i) {
        if (i > 1000000U) {
            return false;
        }
    }
    if (__HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_HSI) {
        __HAL_RCC_SYSCLK_CONFIG(RCC_SYSCLKSOURCE_HSI);
        for (uint32_t i = 0;
             __HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_HSI; ++i) {
            if (i > 1000000U) {
                return false;
            }
        }
    }
    __HAL_RCC_PLL_DISABLE();
    for (uint32_t i = 0; __HAL_RCC_GET_FLAG(RCC_FLAG_PLLRDY) != RESET; ++i) {
        if (i > 1000000U) {
            return false;
        }
    }
    __HAL_RCC_HSE_CONFIG(RCC_HSE_OFF);
    return true;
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

    // «Грязный» старт после Go-команды ROM-DFU: приводим часы к «чистому»
    // виду до настройки PLL (см. clocks_to_hsi — почему это обязательно).
    if (!clocks_to_hsi()) {
        Error_Handler();
    }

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

    // Источник 48 МГц для USB OTG FS (CLK48, DCKCFGR2.CK48MSEL) — ЯВНО PLLQ:
    // после «грязного» старта это поле может указывать на PLLSAI загрузчика,
    // и USB PHY без 48 МГц не поднимется никогда (reset-значению поля
    // после Go доверять нельзя).
    __HAL_RCC_CLK48_CONFIG(RCC_CLK48SOURCE_PLL);

    // Стадия: тактирование поднято.
    blimp::board::led_blink(1);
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
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;  // снять отложенное SysTick-прерывание

    // NVIC — как после сброса: все источники замаскированы, отложенные сняты.
    // Загрузчик сам включит свои прерывания (USB).
    for (uint32_t i = 0; i < 8U; ++i) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    // Наш USB — в reset-состояние: pull-up/периферия не должны мешать
    // перечислению ROM-загрузчика (AN2606: загрузчик поднимает USB сам).
    __HAL_RCC_USB_OTG_FS_FORCE_RESET();
    __HAL_RCC_USB_OTG_FS_RELEASE_RESET();

    // Часы — к состоянию сброса (AN2606 §4.1): SYSCLK=HSI, PLL/HSE выключены.
    (void)clocks_to_hsi();

    // Векторник — на загрузчик (его таблица векторов — на базе system memory).
    // ВАЖНО: у F722 НЕТ программного remap 0x00000000 (как у F4,
    // SYSCFG_MEMRMP.MEM_MODE) — после старта из флеша нулевой адрес алиасит
    // НАШУ флеш, и прерывания загрузчика (USB!) уходили бы в нашу векторную
    // таблицу: ROM-DFU не перечислялся («Unknown USB Device»). Поэтому VTOR
    // обязан указывать на system memory.
    SCB->VTOR = kSysMemBase;
    __DSB();
    __ISB();

    const uint32_t sp = *reinterpret_cast<const uint32_t *>(kSysMemBase);
    const uint32_t rv = *reinterpret_cast<const uint32_t *>(kSysMemBase + 4U);
    __set_MSP(sp);
    // PRIMASK=0 — как после сброса: загрузчик работает на прерываниях (USB),
    // с маской прерываний его перечисление умирало на первом же запросе.
    __enable_irq();
    reinterpret_cast<void (*)()>(rv)();
    while (true) {
    }
}

// ---- Сторожевой таймер + аварийный выход в DFU при зависании ----
// IWDG нельзя остановить после запуска, поэтому watchdog_init() вызывается
// ПОСЛЕ boot_diagnostics_check(): сценарий «зависание -> сброс -> выход в DFU»
// проходит без сторожевого таймера и не сбивает прошивку в DFU посреди записи.
// Таймаут ≈10 с (было 5): старт при -O0 (медленные busy-wait-морги + init +
// IRQ перечисления USB) укладывался в 5 с на грани — сторожевой таймер
// срабатывал ПОСРЕДИ СТАРТА (все карманы показывали «стадия 8» — второй
// led_blink), а не при реальном зависании.
void watchdog_init()
{
    IWDG->KR = 0xCCCCU;  // старт (дальше IWDG не остановить до сброса)
    IWDG->KR = 0x5555U;  // доступ к PR/RLR
    IWDG->PR = 6U;  // делитель /256: LSI 32 кГц / 256 = 125 Гц
    // Таймаут — ручка конфигурации (BLIMP_IWDG_TIMEOUT_MS): 125 Гц после /256.
    IWDG->RLR = static_cast<uint32_t>((BLIMP_IWDG_TIMEOUT_MS * 125ULL) / 1000ULL);
    IWDG->KR = 0xAAAAU;  // перезагрузка счётчика
    while (IWDG->SR != 0U) {
    }
}


}  // namespace

namespace blimp::board {

namespace {

// Busy-wait задержка ≈0.3 с фазы: масштабируется под РЕАЛЬНЫЕ такты —
// конструктор и стартовые морги идут ДО настройки PLL (16 МГц HSI!),
// поэтому константы, калиброванные под 216 МГц, давали морги по ~3 с
// и ~65-секундную загрузку. Не завязана на SysTick/HAL.
void led_delay()
{
    const uint32_t iters = SystemCoreClock / 24U;  // ~7 циклов на итерацию
    for (volatile uint32_t i = 0; i < iters;) {
        i = i + 1;
    }
}

void led_write(bool on)
{
    // LED active-low (BLIMP_LED_ACTIVE_LOW): пин LOW = светодиод горит.
    const GPIO_PinState level =
        (BLIMP_LED_ACTIVE_LOW != 0) == on ? GPIO_PIN_RESET : GPIO_PIN_SET;
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_15, level);
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_14, level);
}

}  // namespace

void led_blink(uint32_t count)
{
    // Мигаем ОБОИМИ LED (PC15/PC14) — защита от промаха по пинам.
    GPIO_InitTypeDef gpio = {};
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    __HAL_RCC_GPIOC_CLK_ENABLE();
    gpio.Pin = GPIO_PIN_14 | GPIO_PIN_15;
    HAL_GPIO_Init(GPIOC, &gpio);

    for (uint32_t i = 0; i < count; ++i) {
        led_write(true);
        led_delay();
        led_write(false);
        led_delay();
    }
}

void led_toggle()
{
    HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_15);
    HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_14);
}

void led_set(bool on)
{
    led_write(on);
}

// Пин-выход (GPIO push-pull, HIGH speed) — моторы DShot.
void gpio_out_pin(GPIO_TypeDef *port, uint16_t pin)
{
    gpio_clock_enable(port);
    GPIO_InitTypeDef gpio = {};
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Pin = pin;
    HAL_GPIO_Init(port, &gpio);
    HAL_GPIO_WritePin(port, pin, GPIO_PIN_RESET);  // idle LOW
}

void dshot_pins_init()
{
    gpio_out_pin(BLIMP_DSHOT_M1_PORT, BLIMP_DSHOT_M1_PIN);
    gpio_out_pin(BLIMP_DSHOT_M2_PORT, BLIMP_DSHOT_M2_PIN);
    gpio_out_pin(BLIMP_DSHOT_M3_PORT, BLIMP_DSHOT_M3_PIN);
    gpio_out_pin(BLIMP_DSHOT_M4_PORT, BLIMP_DSHOT_M4_PIN);
}

void imu_spi_pins_init()
{
    gpio_clock_enable(BLIMP_IMU_SPI_SCK_PORT);
    gpio_clock_enable(BLIMP_IMU_SPI_MISO_PORT);
    gpio_clock_enable(BLIMP_IMU_SPI_MOSI_PORT);
    gpio_clock_enable(BLIMP_IMU_SPI_CS_PORT);

    GPIO_InitTypeDef gpio = {};
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = BLIMP_IMU_SPI_AF;
    gpio.Pin = BLIMP_IMU_SPI_SCK_PIN;
    HAL_GPIO_Init(BLIMP_IMU_SPI_SCK_PORT, &gpio);
    gpio.Pin = BLIMP_IMU_SPI_MOSI_PIN;
    HAL_GPIO_Init(BLIMP_IMU_SPI_MOSI_PORT, &gpio);
    gpio.Pin = BLIMP_IMU_SPI_MISO_PIN;
    HAL_GPIO_Init(BLIMP_IMU_SPI_MISO_PORT, &gpio);

    // CS — программный, выход, idle HIGH.
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pin = BLIMP_IMU_SPI_CS_PIN;
    HAL_GPIO_Init(BLIMP_IMU_SPI_CS_PORT, &gpio);
    HAL_GPIO_WritePin(BLIMP_IMU_SPI_CS_PORT, BLIMP_IMU_SPI_CS_PIN, GPIO_PIN_SET);
}

void watchdog_kick()
{
    IWDG->KR = 0xAAAAU;
}

// Стадия 0 + поиск индикации: прогоняем ВСЕ кандидаты-пины (LED0/LED1,
// частые статусные PC13, пищалка PB2, LED-лента PB3, PA15). Сырые регистры —
// работает и до HAL_Init. Если хоть где-то есть LED/пищалка — увидим/услышим.
// Порядок слотов (считай морги/звуки):
//   1: PC15  2: PC14  3: PC13  4: PB2 (пищалка!)  5: PB3  6: PA15
__attribute__((constructor)) void boot_stage_marker()
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOCEN;
    (void)RCC->AHB1ENR;

    const struct { GPIO_TypeDef *port; uint32_t pin; } slots[] = {
        {GPIOC, 15}, {GPIOC, 14}, {GPIOC, 13}, {GPIOB, 2}, {GPIOB, 3}, {GPIOA, 15},
    };

    for (const auto &s : slots) {
        const uint32_t pinpos = s.pin;
        s.port->MODER = (s.port->MODER & ~(3U << (pinpos * 2U))) | (1U << (pinpos * 2U));
        s.port->OTYPER &= ~(1U << pinpos);
        s.port->OSPEEDR |= (3U << (pinpos * 2U));
        // два морга на слот; для PB2 — звук длиннее. Задержки масштабируются
        // под реальные такты (до PLL это 16 МГц — см. led_delay).
        const uint32_t half =
            SystemCoreClock / ((s.port == GPIOB && pinpos == 2) ? 6U : 24U);
        const int reps = (s.port == GPIOB && pinpos == 2) ? 1 : 2;
        for (int i = 0; i < reps; ++i) {
            s.port->BSRR = (1U << (pinpos + 16U));  // пин LOW — LED горит (active-low)
            for (volatile uint32_t d = 0; d < half;) {
                d = d + 1;
            }
            // Финал слота — LED ВЫКЛЮЧЕН: пин HIGH (LED на плате active-low,
            // см. BLIMP_LED_ACTIVE_LOW). Иначе слот «залипает» горящим.
            s.port->BSRR = (1U << pinpos);
            for (volatile uint32_t d = 0; d < half;) {
                d = d + 1;
            }
        }
    }
}

void init()
{
    // Гигиена «грязного» старта (AN3156 §5.5, прим. 2): ROM-загрузчик при Go
    // оставляет ВИСЯЩИЕ USB-прерывания, свой NVIC и ЖИВОЕ USB-ядро (хост
    // продолжает опрашивать!): внутренний DMA/FIFO ядра шумит на AHB ПОСРЕДИ
    // наших флеш-операций — шинная ошибка (IMPRECISERR -> HardFault; стабильно
    // ловилось в scratch_write на Go-стартах). Маскируем NVIC и СБРАСЫВАЕМ
    // USB-ядро ПЕРВЫМ ДЕЛОМ — до любых инициализаций и flash-записей.
    for (uint32_t i = 0; i < 8U; ++i) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }
    __HAL_RCC_USB_OTG_FS_CLK_ENABLE();
    __HAL_RCC_USB_OTG_FS_FORCE_RESET();
    __HAL_RCC_USB_OTG_FS_RELEASE_RESET();

    // MPU — ВЫКЛЮЧИТЬ: ROM-загрузчик мог оставить защитные области (например,
    // на флеш/регистры как «device» — нарушение даёт ровно BusFault/IMPRECISERR,
    // а не MemManage). У нас MPU не используется.
    MPU->CTRL = 0;
    __DSB();
    __ISB();

    // Аварийная диагностика прошлого запуска (fault/тактирование/зависание) —
    // ДО всего, что может зависнуть; до watchdog_init() (см. boot_diagnostics_check).
    // HAL_Init — ДО диагностики: HAL_FLASH* ждёт завершения по HAL_GetTick.
    HAL_Init();

    // Маркеры стадий — ПОСЛЕ неё: карман должен нести стадию ПРОШЛОГО запуска.
    if (boot_diagnostics_check()) {
        jump_to_system_bootloader();  // аварийный уход в DFU (см. boot_diag.hpp)
    }
    diag_stage(1);

    // Диагностика: если увидели моргание — дошли до инициализации платы.
    led_blink(1);
    diag_stage(2);

    // Отложенный вход в DFU (запрошен до прошлого сброса): прыгаем до HAL_Init.
    if (g_boot_magic_a == kBootMagicA && g_boot_magic_b == kBootMagicB) {
        g_boot_magic_a = 0;
        g_boot_magic_b = 0;
        jump_to_system_bootloader();
    }

    diag_stage(3);
    system_clock_config();
    diag_stage(4);

    // Сторожевой таймер: зависание в любой точке далее -> сброс по IWDG ->
    // на следующем старте boot_diagnostics_check() уводит плату в DFU.
    watchdog_init();

    // Пины UART: радиолинк ELRS (MAVLink-режим) и ESP-мост (UWB).
    uart_pins_init(BLIMP_RADIO_UART_TX_PORT, BLIMP_RADIO_UART_TX_PIN,
                   BLIMP_RADIO_UART_RX_PORT, BLIMP_RADIO_UART_RX_PIN,
                   BLIMP_RADIO_UART_AF);
    uart_pins_init(BLIMP_ESP_UART_TX_PORT, BLIMP_ESP_UART_TX_PIN,
                   BLIMP_ESP_UART_RX_PORT, BLIMP_ESP_UART_RX_PIN,
                   BLIMP_ESP_UART_AF);

    // USB OTG FS: DM/DP в AF, без подтяжек (такты и периферия — в драйвере
    // usb_cdc_stm32).
    usb_pins_init(BLIMP_USB_DM_PORT, BLIMP_USB_DM_PIN, BLIMP_USB_DP_PORT,
                  BLIMP_USB_DP_PIN, BLIMP_USB_AF);

    // SPI IMU: пины (тактирование периферии — в драйвере imu_icm42688).
    imu_spi_pins_init();

    // Моторы DShot ×4 (драйвер — drivers/dshot_stm32).
    dshot_pins_init();

    // TODO: включить тактирование и сконфигурировать пины по blimp_config.h:
    //   BLIMP_BATT_ADC_* (батарея).

    // Стадия: пины готовы.
    led_blink(1);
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
