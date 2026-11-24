#pragma once

#include "core/bridge/esp_link.hpp"

#include <cstdint>

namespace blimp::estimator {

// Сэмпл IMU одного тика. Оси: x — вперёд, y — вправо, z — вниз (согласовать с board!).
struct ImuSample {
    float gyro_rps[3] = {0.0f, 0.0f, 0.0f};   // rad/s
    float accel_mps2[3] = {0.0f, 0.0f, 0.0f}; // м/с²
    uint32_t t_us = 0;
};

struct Attitude {
    float roll_rad = 0.0f;
    float pitch_rad = 0.0f;
    float yaw_rad = 0.0f;
};

// Оценка состояния борта в локальных координатах зала.
struct State {
    float position_m[3] = {0.0f, 0.0f, 0.0f};
    float velocity_mps[3] = {0.0f, 0.0f, 0.0f};
    Attitude attitude;
    bool uwb_valid = false;
};

// Оценка состояния: IMU (ориентация) + UWB от ESP (позиция).
// TODO: реализовать — complementary/Madgwick для ориентации,
// сглаживание UWB-позиции (например, alpha-фильтр / калиман).
class Estimator {
public:
    void reset();
    void predict(const ImuSample &imu, float dt_s);
    void update_uwb(const esp_link::Position &p, float dt_s);

    const State &state() const { return state_; }

private:
    State state_ = {};
};

}  // namespace blimp::estimator
