// Интеграционный слой: суперцикл прошивки.
//
// Порядок вызовов жёсткий и детерминированный:
//   ввод периферии -> оценка состояния -> failsafe -> управление -> смешивание -> моторы.
// Логики здесь быть не должно — только сборка модулей (docs/architecture.md, слой 3).

#include "board/board.hpp"
#include "blimp_config.h"
#include "core/bridge/esp_link.hpp"
#include "core/control/control.hpp"
#include "core/estimator/estimator.hpp"
#include "core/failsafe/failsafe.hpp"
#include "core/mixer/mixer.hpp"

#include <stm32f7xx_hal.h>

namespace {

// Базовый тик суперцикла задаётся в blimp_config.h (BLIMP_LOOP_HZ).
constexpr uint32_t kTickMs = 1000U / BLIMP_LOOP_HZ;

blimp::estimator::Estimator estimator;
blimp::control::Controller controller;
blimp::failsafe::Monitor failsafe;
blimp::mixer::Mixer mixer;
blimp::esp_link::Parser esp_parser;
blimp::control::Setpoint setpoint;

}  // namespace

int main()
{
    blimp::board::init();

    // TODO: инициализация драйверов — IMU (SPI), CRSF (UART), DShot, UART от ESP.

    uint32_t last_ms = HAL_GetTick();
    while (true) {
        const uint32_t now_ms = HAL_GetTick();
        if (now_ms - last_ms < kTickMs) {
            continue;  // ждём следующий тик (TODO: тик от аппаратного таймера, не SysTick)
        }
        const float dt_s = static_cast<float>(now_ms - last_ms) * 1e-3f;
        last_ms = now_ms;

        // 1. Ввод: подкачка UART от ESP -> esp_parser.feed(b) ->
        //    estimator.update_uwb(esp_parser.position(), dt_s); чтение IMU; RC (CRSF).
        // TODO: драйверы.
        (void)esp_parser;

        // 2. Оценка состояния: estimator.predict(imu, dt_s). TODO.

        // 3. Безопасность.
        const blimp::failsafe::Action action =
            failsafe.update({/*rc_ok=*/true, /*uwb_ok=*/true, /*battery_ok=*/true});
        (void)action;  // TODO: применять Kill/Hold к выходам и режиму.

        // 4. Управление -> смешивание -> моторы.
        const blimp::mixer::Axes axes = controller.update(estimator.state(), setpoint, dt_s);
        float motors[blimp::mixer::Mixer::kMotors] = {0.0f, 0.0f, 0.0f, 0.0f};
        mixer.mix(axes, motors);
        (void)motors;  // TODO: motor_output.set(motors) через DShot.
    }
}
