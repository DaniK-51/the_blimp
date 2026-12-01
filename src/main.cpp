// Интеграционный слой: суперцикл прошивки.
//
// Порядок вызовов жёсткий и детерминированный:
//   ввод периферии -> оценка состояния -> failsafe -> управление -> смешивание -> моторы.
// Логики здесь быть не должно — только сборка модулей (docs/architecture.md, слой 3).
//
// Радиолинк: ELRS-приёмник в MAVLink-режиме (UART 460800 8N1) — вход
// RC_CHANNELS_OVERRIDE (ручки) + RADIO_STATUS, выход — телеметрия.

#include "board/board.hpp"
#include "blimp_config.h"
#include "core/control/control.hpp"
#include "core/estimator/estimator.hpp"
#include "core/failsafe/failsafe.hpp"
#include "core/mavlink/link.hpp"
#include "core/mixer/mixer.hpp"
#include "drivers/uart_stm32.hpp"

#include <stm32f7xx_hal.h>

extern "C" void Error_Handler(void);

namespace {

// Базовый тик суперцикла задаётся в blimp_config.h (BLIMP_LOOP_HZ).
constexpr uint32_t kTickMs = 1000U / BLIMP_LOOP_HZ;

// Каналы пульта -> оси ручного задания (конвенция: ch1=roll, ch2=pitch,
// ch3=throttle/forward, ch4=yaw; см. docs/architecture.md, модуль control).
constexpr size_t kRcRoll = 0;
constexpr size_t kRcPitch = 1;
constexpr size_t kRcForward = 2;
constexpr size_t kRcYaw = 3;

blimp::estimator::Estimator estimator;
blimp::control::Controller controller;
blimp::failsafe::Monitor failsafe;
blimp::mixer::Mixer mixer;
blimp::control::Setpoint setpoint;
blimp::mavlink::Link link;
blimp::drivers::Stm32Uart radio_uart(BLIMP_RADIO_UART, BLIMP_RADIO_UART_BAUD);

}  // namespace

int main()
{
    blimp::board::init();
    if (!radio_uart.init()) {
        Error_Handler();
    }

    uint32_t last_ms = HAL_GetTick();
    uint32_t last_rc_ms = last_ms;
    while (true) {
        const uint32_t now_ms = HAL_GetTick();
        if (now_ms - last_ms < kTickMs) {
            continue;  // ждём следующий тик (TODO: тик от аппаратного таймера, не SysTick)
        }
        const float dt_s = static_cast<float>(now_ms - last_ms) * 1e-3f;
        last_ms = now_ms;

        // 1. Ввод: MAVLink-поток от ELRS-приёмника (UART) -> link:
        //    RC_CHANNELS_OVERRIDE -> ручки (estimator.update_rc); прочие
        //    сообщения линка — в link.radio(). UWB-позиция от ESP-моста и
        //    чтение IMU — TODO (отдельные драйверы).
        uint8_t rx_buf[128];
        const size_t rx_n = radio_uart.read(rx_buf, sizeof(rx_buf));
        const blimp::mavlink::Event events = link.parse(rx_buf, rx_n);
        if (blimp::mavlink::has(events, blimp::mavlink::Event::RcChannels)) {
            last_rc_ms = now_ms;
            setpoint.manual.roll = link.rc().norm[kRcRoll];
            setpoint.manual.pitch = link.rc().norm[kRcPitch];
            setpoint.manual.forward = link.rc().norm[kRcForward];
            setpoint.manual.yaw = link.rc().norm[kRcYaw];
        }

        // 2. Оценка состояния: estimator.predict(imu, dt_s) TODO.
        //    TODO: estimator.update_uwb() от ESP-моста (UWB-позиция).

        // 3. Безопасность.
        const bool rc_ok = (now_ms - last_rc_ms) < BLIMP_RC_TIMEOUT_MS;
        const blimp::failsafe::Action action = failsafe.update(
            {/*rc_ok=*/rc_ok, /*uwb_ok=*/estimator.state().uwb_valid, /*battery_ok=*/true});
        (void)action;  // TODO: применять Kill/Hold к выходам и режиму.

        // 4. Управление -> смешивание -> моторы.
        const blimp::mixer::Axes axes = controller.update(estimator.state(), setpoint, dt_s);
        float motors[blimp::mixer::Mixer::kMotors] = {0.0f, 0.0f, 0.0f, 0.0f};
        mixer.mix(axes, motors);
        (void)motors;  // TODO: motor_output.set(motors) через DShot.

        // 5. Телеметрия наружу (link с рейт-планировщиком и flow control).
        blimp::mavlink::Telemetry tlm;
        tlm.uptime_s = now_ms / 1000U;
        tlm.armed = false;      // TODO: состояние arm
        tlm.battery_mv = 0;     // TODO: ADC батареи
        tlm.time_boot_ms = now_ms;
        tlm.time_us = static_cast<uint64_t>(now_ms) * 1000ULL;
        for (size_t i = 0; i < 3; ++i) {
            tlm.position_m[i] = estimator.state().position_m[i];
            tlm.velocity_mps[i] = estimator.state().velocity_mps[i];
            // TODO: сырой UWB-сэмпл (estimator::UwbSample) от ESP-моста.
            tlm.uwb_m[i] = estimator.state().position_m[i];
        }
        tlm.uwb_age_ms = 0;
        tlm.uwb_quality = estimator.state().uwb_valid ? 100 : 0;
        tlm.uwb_valid = estimator.state().uwb_valid;

        uint8_t tx_buf[blimp::mavlink::kMaxFrameLen];
        const size_t tx_n = link.encode_due(now_ms, tlm, tx_buf, sizeof(tx_buf));
        if (tx_n > 0) {
            radio_uart.write(tx_buf, tx_n);
        }
    }
}
