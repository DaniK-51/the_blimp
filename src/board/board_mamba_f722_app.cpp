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

// Диагностика аварий/зависаний (см. boot_diagnostics_check): причина
// аварийного старта и последняя стадия выполнения переживают NVIC_SystemReset.
__attribute__((section(".noinit"))) volatile uint32_t g_diag_boot;
__attribute__((section(".noinit"))) volatile uint32_t g_diag_stage;
__attribute__((section(".noinit"))) volatile uint32_t g_diag_count;  // счётчик стартов
__attribute__((section(".noinit"))) volatile uint32_t g_diag_cfsr;   // регистры сбоя
__attribute__((section(".noinit"))) volatile uint32_t g_diag_hfsr;   // (заполняются
__attribute__((section(".noinit"))) volatile uint32_t g_diag_bfar;   // в обработчике,
__attribute__((section(".noinit"))) volatile uint32_t g_diag_mmfar;  // переживают сброс)
__attribute__((section(".noinit"))) volatile uint32_t g_diag_pc;     // PC виновника
__attribute__((section(".noinit"))) volatile uint32_t g_diag_lr;     // LR из кадра

}  // namespace

namespace blimp::board {
// Диагностика USB-стека (раскладка — в board.hpp): пишет драйвер
// usb_cdc_stm32, копия уезжает в scratch-сектор при каждом старте.
__attribute__((section(".noinit"))) volatile uint32_t g_usb_diag[5];
}  // namespace blimp::board

namespace {
constexpr uint32_t kDiagBootMagic = 0x44494100UL;  // "DIА" (мл. байт — под kind)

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

    // «Грязный» старт после Go-команды ROM-DFU (AN2606; backlog/
    // research-boot-stm32f722.md): загрузчик оставил RCC настроенным под себя —
    // PLL включён и является источником SYSCLK (60 МГц, свои M/N/P/Q).
    // HAL_RCC_OscConfig отказывается переконфигурировать PLL, пока он —
    // источник SYSCLK (возвращает HAL_ERROR, см. stm32f7xx_hal_rcc.c),
    // и мы навсегда падали в Error_Handler ДО инициализации USB.
    // Приводим часы к «чистому» виду до настройки: SYSCLK := HSI, PLL := off.
    __HAL_RCC_HSI_ENABLE();
    for (uint32_t i = 0; __HAL_RCC_GET_FLAG(RCC_FLAG_HSIRDY) == RESET; ++i) {
        if (i > 1000000U) {
            Error_Handler();
        }
    }
    if (__HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_HSI) {
        __HAL_RCC_SYSCLK_CONFIG(RCC_SYSCLKSOURCE_HSI);
        for (uint32_t i = 0; __HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_HSI; ++i) {
            if (i > 1000000U) {
                Error_Handler();
            }
        }
    }
    __HAL_RCC_PLL_DISABLE();
    for (uint32_t i = 0; __HAL_RCC_GET_FLAG(RCC_FLAG_PLLRDY) != RESET; ++i) {
        if (i > 1000000U) {
            Error_Handler();
        }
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

    // Часы — к состоянию сброса (AN2606 §4.1 требует выключить PLL/HSE перед
    // прыжком в system memory: загрузчик настраивает часы сам, 60 МГц).
    __HAL_RCC_HSI_ENABLE();
    for (uint32_t i = 0; __HAL_RCC_GET_FLAG(RCC_FLAG_HSIRDY) == RESET; ++i) {
        if (i > 1000000U) {
            break;
        }
    }
    if (__HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_HSI) {
        __HAL_RCC_SYSCLK_CONFIG(RCC_SYSCLKSOURCE_HSI);
        for (uint32_t i = 0;
             __HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_HSI; ++i) {
            if (i > 1000000U) {
                break;
            }
        }
    }
    __HAL_RCC_PLL_DISABLE();
    for (uint32_t i = 0; __HAL_RCC_GET_FLAG(RCC_FLAG_PLLRDY) != RESET; ++i) {
        if (i > 1000000U) {
            break;
        }
    }
    __HAL_RCC_HSE_CONFIG(RCC_HSE_OFF);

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

// ---- Аварийный самодиагноз: агрегатная запись в scratch-сектор при старте.
// Сектор 4 (0x08010000, 64K) — ВНЕ образа прошивки (<64K); читается из DFU:
//   ./tools/boot_test.sh --fault
// Раскладка (56 байт):
//   [0] магия|kind (0xFFFFFFFF — без аварий); kind: 1..4 = класс fault,
//       0xF0 = ошибка тактирования, 0xFF = зависание (IWDG)
//   [1] флаги источника сброса RCC->CSR (POR/BOR/PIN/SFT/IWDG/...)
//   [2] счётчик стартов в сессии питания
//   [3] последняя стадия (diag_stage)
//   [4..7] CFSR / HFSR / BFAR / MMFAR
//   [8..12] диагностика USB прошлого запуска (см. board.hpp, g_usb_diag)
//   [13] PC виновной инструкции (из стека исключения; сверить с blimp_fc.map)
constexpr uint32_t kFaultScratchAddr = 0x08010000U;
constexpr uint32_t kFaultMagic = 0xFA017C00U;

// Ожидание flash-операции (erase/program) с закрытием гонки AHB: BSY
// выставляется НЕ мгновенно после старта (особено на высоких тактах
// «грязного» старта) — если сразу опросить «BSY == 0», следующая запись
// уходит в занятый контроллер и ТЕРЯЕТСЯ либо даёт шинную ошибку
// (IMPRECISERR -> HardFault; ловилось на железе как «в кармане отдельные
// слова»). Ждём СТАРТ операции (BSY=1), затем ЕЁ завершения (BSY=0).
void wait_flash_op()
{
    uint32_t guard = 0;
    while ((FLASH->SR & FLASH_SR_BSY) == 0U) {
        if (++guard > 1000000U) {
            return;  // старт не виден — выходим, не зависаем
        }
    }
    while ((FLASH->SR & FLASH_SR_BSY) != 0U) {
    }
}

void scratch_write(uint32_t kind, uint32_t reset_flags)
{
    volatile uint32_t *dst = reinterpret_cast<volatile uint32_t *>(kFaultScratchAddr);
    const uint32_t words[15] = {
        (kind == 0) ? 0xFFFFFFFFU : (kFaultMagic | kind),
        reset_flags,
        g_diag_count,
        g_diag_stage,
        g_diag_cfsr,
        g_diag_hfsr,
        g_diag_bfar,
        g_diag_mmfar,
        blimp::board::g_usb_diag[0],
        blimp::board::g_usb_diag[1],
        blimp::board::g_usb_diag[2],
        blimp::board::g_usb_diag[3],
        blimp::board::g_usb_diag[4],
        g_diag_pc,
        g_diag_lr,
    };

    // Флеш-операции — ТОЛЬКО через штатный HAL-драйвер (HAL_FLASH*): он
    // соблюдает требуемую последовательность стирания/программирования и
    // сам дожидается завершения. Сырые записи (наш прежний вариант) на
    // «грязных» стартах (Go из ROM-загрузчика) стабильно давали шинную
    // ошибку (IMPRECISERR -> HardFault).
    if (HAL_FLASH_Unlock() != HAL_OK) {
        return;
    }
    FLASH_EraseInitTypeDef er = {};
    er.TypeErase = FLASH_TYPEERASE_SECTORS;
    er.Sector = FLASH_SECTOR_4;
    er.NbSectors = 1;
    er.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    uint32_t sector_error = 0;
    if (HAL_FLASHEx_Erase(&er, &sector_error) != HAL_OK) {
        (void)HAL_FLASH_Lock();
        return;
    }
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD,
                              kFaultScratchAddr + 4U * i, words[i]) != HAL_OK) {
            break;
        }
        (void)dst;  // данные пишутся через HAL, указатель — для читателей
    }
    (void)HAL_FLASH_Lock();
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
    IWDG->PR = 6U;       // делитель /256: LSI 32 кГц / 256 = 125 Гц
    IWDG->RLR = 1250U;   // таймаут ≈ 10 с
    IWDG->KR = 0xAAAAU;  // перезагрузка счётчика
    while (IWDG->SR != 0U) {
    }
}

// Стартовая диагностика: если прошлый запуск упал (fault/ошибка тактирования —
// магия g_diag_boot) или завис (сброс по IWDG) — фиксируем причину в
// scratch-сектор flash и уходим в DFU: плата сама перечисляется как STM32
// BOOTLOADER, а данные читаются dfu-util из 0x08010000 (см. tools/boot_test.sh).
// Морги перед уходом (LED active-low): 1..4 — класс fault, 6 — тактирование,
// 8 — зависание (IWDG).
void boot_diagnostics_check()
{
    const uint32_t csr = RCC->CSR;
    RCC->CSR |= RCC_CSR_RMVF;  // сброс флагов источника сброса

    // После включения питания .noinit — мусор: обнуляем диагностические
    // слова, чтобы карман не пугал случайными значениями (count/stage/регистры).
    if ((csr & RCC_CSR_PORRSTF) != 0U) {
        g_diag_boot = 0;
        g_diag_stage = 0;
        g_diag_count = 0;
        g_diag_cfsr = 0;
        g_diag_hfsr = 0;
        g_diag_bfar = 0;
        g_diag_mmfar = 0;
    }

    const bool wdg = (csr & RCC_CSR_IWDGRSTF) != 0U;
    const bool faulted = (g_diag_boot & 0xFFFFFF00U) == kDiagBootMagic;
    const uint32_t kind = faulted ? (g_diag_boot & 0xFFU) : (wdg ? 0xFFU : 0U);
    g_diag_boot = 0;
    g_diag_count = g_diag_count + 1U;

    // Пишем агрегат ВСЕГДА: след «счётчик стартов + источник сброса» — главный
    // свидетель петли перезапусков (сектор стирается целиком, поэтому регистры
    // сбоя берутся из .noinit, а не копируются из flash).
    scratch_write(kind, csr);

    if (kind == 0) {
        return;  // обычный старт
    }

    error_led_init();
    const uint32_t blinks = (kind == 0xFFU) ? 8U : (kind == 0xF0U) ? 6U : kind;
    const uint32_t phase = SystemCoreClock / 24U;  // ≈0.3 с фазы при любых тактах
    for (uint32_t k = 0; k < blinks; ++k) {
        HAL_GPIO_WritePin(GPIOC, GPIO_PIN_15, GPIO_PIN_RESET);  // LED горит
        for (volatile uint32_t i = 0; i < phase;) {
            i = i + 1;
        }
        HAL_GPIO_WritePin(GPIOC, GPIO_PIN_15, GPIO_PIN_SET);
        for (volatile uint32_t i = 0; i < phase;) {
            i = i + 1;
        }
    }
    jump_to_system_bootloader();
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

void diag_stage(uint32_t stage)
{
    g_diag_stage = stage;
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
    boot_diagnostics_check();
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

    // TODO: включить тактирование и сконфигурировать пины по blimp_config.h:
    //   BLIMP_DSHOT_* (моторы), BLIMP_BATT_ADC_* (батарея).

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

extern "C" {

// Fault-обработчики (stm32f7xx_it.c): сохраняем регистры сбоя в scratch-сектор
// flash, помечаем аварийный старт в .noinit и СБРАСЫВАЕМ МК — выход в DFU
// делает boot_diagnostics_check() следующего старта (до включения IWDG:
// остановить его нельзя). Причина читается из 0x08010000 (см. fault_scratch_write).
// kind: 1=HardFault, 2=MemManage, 3=BusFault, 4=UsageFault.
extern "C" [[noreturn]] void blimp_fault(uint32_t kind, uint32_t stacked_pc,
                                         uint32_t stacked_lr)
{
    __disable_irq();
    // Регистры сбоя — в .noinit (переживают NVIC_SystemReset); в flash их
    // пишет boot_diagnostics_check() следующего старта.
    g_diag_cfsr = SCB->CFSR;
    g_diag_hfsr = SCB->HFSR;
    g_diag_bfar = SCB->BFAR;
    g_diag_mmfar = SCB->MMFAR;
    g_diag_pc = stacked_pc;  // PC виновной инструкции (из стека исключения)
    g_diag_lr = stacked_lr;  // LR — цепочка вызовов
    g_diag_boot = kDiagBootMagic | kind;
    __DSB();
    NVIC_SystemReset();
    while (true) {
    }
}

// Ошибки тактирования и прочие фатальные условия (не fault-исключения):
// тот же путь — метка в .noinit + сброс -> выход в DFU на следующем старте.
void Error_Handler()
{
    __disable_irq();
    g_diag_cfsr = 0;
    g_diag_hfsr = 0;
    g_diag_bfar = 0;
    g_diag_mmfar = 0;
    g_diag_boot = kDiagBootMagic | 0xF0U;
    __DSB();
    NVIC_SystemReset();
    while (true) {
    }
}

}  // extern "C"
