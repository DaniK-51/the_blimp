#pragma once

// Физика виртуального дирижабля (этап А плана — упрощённая модель).
// Чистый C++, без HAL, детерминирована. Скелет этапа 0:
// TODO(этап 1): тяга по геометрии моторов, сопротивление, плавучесть,
// инерция + валидационные тесты свойств — см. software-plan.md, раздел 3.1.

namespace blimp::sim {

struct MotorCommands {
    float m[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // -1..1, bidirectional
};

struct PhysicsState {
    double x_m = 0.0, y_m = 0.0, z_m = 0.0;      // локальные координаты зала
    double yaw_rad = 0.0;
    double vx_mps = 0.0, vy_mps = 0.0, vz_mps = 0.0;
    double yaw_rate_rps = 0.0;
};

class Physics {
public:
    void set_commands(const MotorCommands &c) { commands_ = c; }
    void step(double dt_s);
    const PhysicsState &state() const { return state_; }

private:
    MotorCommands commands_;
    PhysicsState state_;
};

}  // namespace blimp::sim
