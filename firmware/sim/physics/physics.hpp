#pragma once

// Физика виртуального дирижабля — этап А (упрощённая модель),
// см. ../backlog/software-plan.md, раздел 3.1.
//
// Степени свободы: позиция (x, y, z) в локальных координатах зала (z вверх)
// и курс yaw (положительный — против часовой стрелки вокруг +z), плюс
// скорости vx, vy, vz (мировые оси, как в телеметрии LOCAL_POSITION_NED)
// и yaw_rate.
//
// Силы:
//   * тяга 4 моторов (команды ±1, bidirectional) по геометрии крепления —
//     сила в плоскости корпуса + момент рыскания от рычага/асимметрии;
//   * линейное + квадратичное сопротивление по осям корпуса;
//   * демпфирование рыскания;
//   * постоянный избыток/дефицит плавучести (малая вертикальная сила).
//
// Интегрирование: semi-implicit Euler, фиксированный dt через step(dt),
// детерминированно (без RNG). Чистый C++, без HAL.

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

// Один мотор: позиция крепления в плоскости корпуса, направление тяги в
// осях корпуса (x — вперёд, y — влево) и вклад в момент рыскания.
// Момент рыскания от тяги T:
//   M = T * (pos_x_m * dir_y - pos_y_m * dir_x + yaw_gain)
// Первое слагаемое — рычаг (r x F), второе — асимметрия/паразитный момент.
struct MotorParams {
    double pos_x_m = 0.0;
    double pos_y_m = 0.0;
    double dir_x = 1.0;
    double dir_y = 0.0;
    double yaw_gain = 0.0;
};

struct Params {
    double mass_kg = 2.0;
    double yaw_inertia_kgm2 = 1.5;

    double thrust_max_n = 1.0;  // тяга одного мотора при команде 1

    // Сопротивление по осям корпуса: F = -(lin*v + quad*v*|v|).
    double drag_lin_x = 0.5, drag_lin_y = 0.8, drag_lin_z = 1.0;    // Н*с/м
    double drag_quad_x = 0.8, drag_quad_y = 1.2, drag_quad_z = 1.5;  // Н*с^2/м^2

    // Демпфирование рыскания: M = -(yaw_damp_lin*r + yaw_damp_quad*r*|r|).
    double yaw_damp_lin = 0.4;
    double yaw_damp_quad = 0.3;

    double buoyancy_n = 0.0;  // постоянная вертикальная сила (+вверх)

    // Геометрия моторов: 0 — передний левый, 1 — передний правый,
    // 2 — задний левый, 3 — задний правый.
    MotorParams motors[4] = {
        {0.6, 0.35},
        {0.6, -0.35},
        {-0.6, 0.35},
        {-0.6, -0.35},
    };
};

class Physics {
public:
    Physics() = default;
    explicit Physics(const Params &p) : params_(p) {}

    void set_commands(const MotorCommands &c) { commands_ = c; }
    // Начальное состояние (сценарии и тесты); шаг детерминирован.
    void set_state(const PhysicsState &s) { state_ = s; }
    void step(double dt_s);
    const PhysicsState &state() const { return state_; }
    const Params &params() const { return params_; }

private:
    Params params_;
    MotorCommands commands_;
    PhysicsState state_;
};

}  // namespace blimp::sim
