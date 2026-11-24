#pragma once

#include "core/estimator/estimator.hpp"
#include "core/mixer/mixer.hpp"

namespace blimp::control {

// Задание контура управления.
struct Setpoint {
    bool position_hold = false;      // false — ручной режим (оси с пульта)
    float target_m[3] = {0.0f, 0.0f, 0.0f};
    mixer::Axes manual;              // ручные оси [-1, 1]
};

// Контур управления.
// TODO: реализовать — rate/attitude PID для ручного стабилизированного режима,
// удержание позиции (position_hold) поверх UWB-оценки.
class Controller {
public:
    mixer::Axes update(const estimator::State &state, const Setpoint &sp, float dt_s);

private:
    // TODO: PID-состояния.
};

}  // namespace blimp::control
