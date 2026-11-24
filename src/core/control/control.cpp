#include "core/control/control.hpp"

namespace blimp::control {

mixer::Axes Controller::update(const estimator::State &state, const Setpoint &sp, float dt_s)
{
    // TODO: position_hold — замкнуть позицию/скорость по state и sp.target_m.
    (void)state;
    (void)dt_s;

    if (sp.position_hold) {
        // Пока не реализовано — безопасный ноль.
        return mixer::Axes{};
    }
    return sp.manual;
}

}  // namespace blimp::control
