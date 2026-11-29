#include "physics/physics.hpp"

#include <cmath>

namespace blimp::sim {

void Physics::step(double dt_s)
{
    // Скелет: суммарная тяга -> продольное ускорение, разница бортов -> рыскание.
    // TODO(этап 1): полноценная модель (software-plan.md §3.1) + тесты свойств.
    const double thrust =
        (commands_.m[0] + commands_.m[1] + commands_.m[2] + commands_.m[3]) * 0.25;
    const double yaw_t =
        ((commands_.m[0] + commands_.m[2]) - (commands_.m[1] + commands_.m[3])) * 0.25;

    state_.vx_mps += thrust * dt_s;
    state_.yaw_rate_rps += yaw_t * 0.5 * dt_s;

    // Мировые скорости из курса.
    state_.x_m += state_.vx_mps * std::cos(state_.yaw_rad) * dt_s;
    state_.y_m += state_.vx_mps * std::sin(state_.yaw_rad) * dt_s;
    state_.z_m += state_.vz_mps * dt_s;
    state_.yaw_rad += state_.yaw_rate_rps * dt_s;
}

}  // namespace blimp::sim
