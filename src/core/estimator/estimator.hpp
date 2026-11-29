#pragma once

#include <cstdint>

namespace blimp::estimator {

// Сэмпл IMU одного тика. Оси: x — вперёд, y — вправо, z — вниз (согласовать с board!).
struct ImuSample {
    float gyro_rps[3] = {0.0f, 0.0f, 0.0f};   // rad/s
    float accel_mps2[3] = {0.0f, 0.0f, 0.0f}; // м/с²
    uint32_t t_us = 0;
};

// UWB-позиция от бортового моста (ESP → FC, MAVLink-сообщение диалекта).
// Локальные координаты зала, метры.
struct UwbSample {
    float x_m = 0.0f;
    float y_m = 0.0f;
    float z_m = 0.0f;
    uint16_t age_ms = 0;  // возраст данных на момент отправки мостом
    bool valid = false;   // есть ли валидный UWB-фикс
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

// Оценка состояния: IMU (ориентация) + UWB от моста (позиция).
// TODO: реализовать — complementary/Madgwick для ориентации,
// сглаживание UWB-позиции (например, alpha-фильтр / калиман).
class Estimator {
public:
    void reset();
    void predict(const ImuSample &imu, float dt_s);
    void update_uwb(const UwbSample &p, float dt_s);

    const State &state() const { return state_; }

private:
    State state_ = {};
};

}  // namespace blimp::estimator
