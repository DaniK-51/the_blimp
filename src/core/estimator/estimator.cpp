#include "core/estimator/estimator.hpp"

namespace blimp::estimator {

void Estimator::reset()
{
    state_ = State{};
}

void Estimator::predict(const ImuSample &imu, float dt_s)
{
    // TODO: интегрирование гироскопа + коррекция по акселям (ориентация).
    (void)imu;
    (void)dt_s;
}

void Estimator::update_uwb(const esp_link::Position &p, float dt_s)
{
    // TODO: сглаживание позиции и оценка скорости.
    (void)dt_s;
    if (p.valid) {
        state_.position_m[0] = p.x_m;
        state_.position_m[1] = p.y_m;
        state_.position_m[2] = p.z_m;
        state_.uwb_valid = true;
    } else {
        state_.uwb_valid = false;
    }
}

}  // namespace blimp::estimator
