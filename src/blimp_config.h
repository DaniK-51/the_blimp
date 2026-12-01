#pragma once

// blimp_config.h — ЕДИНСТВЕННОЕ место всех ручек конфигурации прошивки.
//
// Каждое значение обёрнуто в #ifndef: его можно переопределить без правки
// файла — флагом компилятора, например:
//   -DBLIMP_ESP_UART_BAUD=115200U
//
// Значения по умолчанию — ЗАГЛУШКИ (кроме отмеченных): уточняются по фактической
// плате Mamba F722 APP (шелкография/схема/бетафлайт-таргет как справка по пинам).
// Связано: docs/hardware.md.

/* ==================== MCU и память ==================== */

// Модель MCU (информационно). Должна совпадать с тем, что подобрано в
// src/board/stm32f722_flash.ld (объёмы FLASH/RAM) и в имени startup-файла.
#ifndef BLIMP_MCU_MODEL
#define BLIMP_MCU_MODEL "STM32F722RET6"   // TODO: сверить с шелкографией платы
#endif

/* ==================== Тактирование ==================== */

#ifndef BLIMP_HSE_HZ
#define BLIMP_HSE_HZ 8000000U             // TODO: кварц на плате (часто 8 или 25 МГц)
#endif

#ifndef BLIMP_SYSCLK_HZ
#define BLIMP_SYSCLK_HZ 216000000U        // TODO: целевая частота ядра (F7: до 216 МГц)
#endif

/* ==================== Суперцикл ==================== */

#ifndef BLIMP_LOOP_HZ
#define BLIMP_LOOP_HZ 1000U               // базовый тик, Гц
#endif

/* ==================== Флот ==================== */

// SysID борта в MAVLink: уникален для каждого аппарата флота (1..N).
#ifndef BLIMP_SYSID
#define BLIMP_SYSID 1U
#endif

/* ==================== UART: ESP-мост (UWB +телеметрия) ==================== */
// Мост: UWB-позиция в FC и MAVLink-телеметрия/команды по Wi-Fi.
// TODO: пины/UART/AF — заглушки, уточнить по разводке платы.

#ifndef BLIMP_ESP_UART
#define BLIMP_ESP_UART USART2
#endif
#ifndef BLIMP_ESP_UART_BAUD
#define BLIMP_ESP_UART_BAUD 921600U
#endif
#ifndef BLIMP_ESP_UART_TX_PORT
#define BLIMP_ESP_UART_TX_PORT GPIOA
#endif
#ifndef BLIMP_ESP_UART_TX_PIN
#define BLIMP_ESP_UART_TX_PIN GPIO_PIN_2
#endif
#ifndef BLIMP_ESP_UART_RX_PORT
#define BLIMP_ESP_UART_RX_PORT GPIOA
#endif
#ifndef BLIMP_ESP_UART_RX_PIN
#define BLIMP_ESP_UART_RX_PIN GPIO_PIN_3
#endif
#ifndef BLIMP_ESP_UART_AF
#define BLIMP_ESP_UART_AF GPIO_AF7_USART2
#endif

/* ==================== UART: CRSF (ELRS) ==================== */
// TODO: пины/UART/AF — заглушки. Бод CRSF обычно 420000.

#ifndef BLIMP_CRSF_UART
#define BLIMP_CRSF_UART USART1
#endif
#ifndef BLIMP_CRSF_UART_BAUD
#define BLIMP_CRSF_UART_BAUD 420000U
#endif
#ifndef BLIMP_CRSF_UART_TX_PORT
#define BLIMP_CRSF_UART_TX_PORT GPIOA
#endif
#ifndef BLIMP_CRSF_UART_TX_PIN
#define BLIMP_CRSF_UART_TX_PIN GPIO_PIN_9
#endif
#ifndef BLIMP_CRSF_UART_RX_PORT
#define BLIMP_CRSF_UART_RX_PORT GPIOA
#endif
#ifndef BLIMP_CRSF_UART_RX_PIN
#define BLIMP_CRSF_UART_RX_PIN GPIO_PIN_10
#endif
#ifndef BLIMP_CRSF_UART_AF
#define BLIMP_CRSF_UART_AF GPIO_AF7_USART1
#endif

/* ============ UART: радиолинк ELRS (MAVLink-режим) ============ */
// ELRS в MAVLink-режиме (вариант Б): UART FC ↔ RX фиксированно 460800 8N1,
// чистый MAVLink-поток. Вход: RC_CHANNELS_OVERRIDE (ручки, 100 Гц) и
// RADIO_STATUS (flow control/качество, 100 Гц); выход: телеметрия.
// Подробности: docs/protocol.md, docs/adr/0003, backlog/research-elrs-mavlink-compat.md.

#ifndef BLIMP_RADIO_UART
#define BLIMP_RADIO_UART USART1
#endif
#ifndef BLIMP_RADIO_UART_BAUD
#define BLIMP_RADIO_UART_BAUD 460800U   // фиксировано прошивкой ELRS в MAVLink-режиме!
#endif
#ifndef BLIMP_RADIO_UART_TX_PORT
#define BLIMP_RADIO_UART_TX_PORT GPIOA
#endif
#ifndef BLIMP_RADIO_UART_TX_PIN
#define BLIMP_RADIO_UART_TX_PIN GPIO_PIN_9
#endif
#ifndef BLIMP_RADIO_UART_RX_PORT
#define BLIMP_RADIO_UART_RX_PORT GPIOA
#endif
#ifndef BLIMP_RADIO_UART_RX_PIN
#define BLIMP_RADIO_UART_RX_PIN GPIO_PIN_10
#endif
#ifndef BLIMP_RADIO_UART_AF
#define BLIMP_RADIO_UART_AF GPIO_AF7_USART1
#endif

/* ==================== Телеметрия: периоды и flow control ==================== */
// Периоды исходящей телеметрии (рейт-планировщик link). Частоты — минимально
// достаточные: пропускная способность ELRS-MAVLink мала (~0.6–2.4 кБ/с).

#ifndef BLIMP_HEARTBEAT_PERIOD_MS
#define BLIMP_HEARTBEAT_PERIOD_MS 1000U
#endif
#ifndef BLIMP_SYS_STATUS_PERIOD_MS
#define BLIMP_SYS_STATUS_PERIOD_MS 1000U
#endif
#ifndef BLIMP_LOCAL_POSITION_PERIOD_MS
#define BLIMP_LOCAL_POSITION_PERIOD_MS 100U
#endif
#ifndef BLIMP_UWB_STATUS_PERIOD_MS
#define BLIMP_UWB_STATUS_PERIOD_MS 100U
#endif

// Flow control по RADIO_STATUS.txbuf (свободный % TX-буфера приёмника):
// отправка ставится на паузу ниже BLIMP_TXBUF_PAUSE_PCT и возобновляется от
// BLIMP_TXBUF_RESUME_PCT (гистерезис).

#ifndef BLIMP_TXBUF_PAUSE_PCT
#define BLIMP_TXBUF_PAUSE_PCT 50U
#endif
#ifndef BLIMP_TXBUF_RESUME_PCT
#define BLIMP_TXBUF_RESUME_PCT 90U
#endif

/* ==================== SPI: IMU ==================== */
// TODO: пины/SPI — заглушки. Тип IMU определяет драйвер.

#ifndef BLIMP_IMU_SPI
#define BLIMP_IMU_SPI SPI1
#endif
#ifndef BLIMP_IMU_SPI_SCK_PORT
#define BLIMP_IMU_SPI_SCK_PORT GPIOA
#endif
#ifndef BLIMP_IMU_SPI_SCK_PIN
#define BLIMP_IMU_SPI_SCK_PIN GPIO_PIN_5
#endif
#ifndef BLIMP_IMU_SPI_MISO_PORT
#define BLIMP_IMU_SPI_MISO_PORT GPIOA
#endif
#ifndef BLIMP_IMU_SPI_MISO_PIN
#define BLIMP_IMU_SPI_MISO_PIN GPIO_PIN_6
#endif
#ifndef BLIMP_IMU_SPI_MOSI_PORT
#define BLIMP_IMU_SPI_MOSI_PORT GPIOA
#endif
#ifndef BLIMP_IMU_SPI_MOSI_PIN
#define BLIMP_IMU_SPI_MOSI_PIN GPIO_PIN_7
#endif
#ifndef BLIMP_IMU_SPI_CS_PORT
#define BLIMP_IMU_SPI_CS_PORT GPIOA
#endif
#ifndef BLIMP_IMU_SPI_CS_PIN
#define BLIMP_IMU_SPI_CS_PIN GPIO_PIN_4
#endif

/* ==================== DShot: моторы ==================== */
// TODO: таймер/каналы/пины — заглушки, уточнить по разводке платы.

#ifndef BLIMP_DSHOT_RATE
#define BLIMP_DSHOT_RATE 600U             // DShot300 или DShot600
#endif
#ifndef BLIMP_DSHOT_TIM
#define BLIMP_DSHOT_TIM TIM3
#endif
#ifndef BLIMP_DSHOT_M1_PORT
#define BLIMP_DSHOT_M1_PORT GPIOB
#endif
#ifndef BLIMP_DSHOT_M1_PIN
#define BLIMP_DSHOT_M1_PIN GPIO_PIN_0
#endif
#ifndef BLIMP_DSHOT_M2_PORT
#define BLIMP_DSHOT_M2_PORT GPIOB
#endif
#ifndef BLIMP_DSHOT_M2_PIN
#define BLIMP_DSHOT_M2_PIN GPIO_PIN_1
#endif
#ifndef BLIMP_DSHOT_M3_PORT
#define BLIMP_DSHOT_M3_PORT GPIOB
#endif
#ifndef BLIMP_DSHOT_M3_PIN
#define BLIMP_DSHOT_M3_PIN GPIO_PIN_4
#endif
#ifndef BLIMP_DSHOT_M4_PORT
#define BLIMP_DSHOT_M4_PORT GPIOB
#endif
#ifndef BLIMP_DSHOT_M4_PIN
#define BLIMP_DSHOT_M4_PIN GPIO_PIN_5
#endif

/* ==================== Батарея (ADC) ==================== */

#ifndef BLIMP_BATT_ADC
#define BLIMP_BATT_ADC ADC1
#endif
#ifndef BLIMP_BATT_ADC_CHANNEL
#define BLIMP_BATT_ADC_CHANNEL ADC_CHANNEL_1
#endif
#ifndef BLIMP_BATT_DIVIDER
#define BLIMP_BATT_DIVIDER 11.0f          // коэффициент делителя напряжения
#endif
#ifndef BLIMP_BATT_LOW_MV
#define BLIMP_BATT_LOW_MV 6400U           // TODO: под АКБ, суммарно, мВ
#endif
#ifndef BLIMP_BATT_CRIT_MV
#define BLIMP_BATT_CRIT_MV 6000U          // TODO: под АКБ, суммарно, мВ
#endif

/* ==================== Failsafe: таймауты ==================== */

#ifndef BLIMP_RC_TIMEOUT_MS
#define BLIMP_RC_TIMEOUT_MS 500U          // потеря RC -> Kill
#endif
#ifndef BLIMP_UWB_TIMEOUT_MS
#define BLIMP_UWB_TIMEOUT_MS 300U         // потеря UWB -> Hold
#endif
