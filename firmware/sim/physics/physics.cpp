#include "physics.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace blimp::sim {
namespace {

double clamp_unit(float cmd)
{
    return std::clamp(static_cast<double>(cmd), -1.0, 1.0);
}

}  // namespace

void Physics::step(double dt_s)
{
    if (!(dt_s > 0.0)) {
        return;
    }

    const Params &p = params_;
    const double yaw = state_.yaw_rad;
    const double c = std::cos(yaw);
    const double s = std::sin(yaw);

    // Скорости в осях корпуса (x — вперёд, y — влево, z — вверх).
    const double u = state_.vx_mps * c + state_.vy_mps * s;
    const double v = -state_.vx_mps * s + state_.vy_mps * c;
    const double w = state_.vz_mps;

    // Сопротивление по осям корпуса: линейное + квадратичное.
    const double drag_u = -(p.drag_lin_x * u + p.drag_quad_x * u * std::fabs(u));
    const double drag_v = -(p.drag_lin_y * v + p.drag_quad_y * v * std::fabs(v));
    const double drag_w = -(p.drag_lin_z * w + p.drag_quad_z * w * std::fabs(w));

    // Тяга моторов -> сила в плоскости корпуса + момент рыскания от рычага
    // (pos x dir) и асимметрии (yaw_gain).
    double thrust_x = 0.0;
    double thrust_y = 0.0;
    double yaw_moment = 0.0;
    for (int i = 0; i < 4; ++i) {
        const double t = clamp_unit(commands_.m[i]) * p.thrust_max_n;
        const MotorParams &m = p.motors[i];
        thrust_x += t * m.dir_x;
        thrust_y += t * m.dir_y;
        yaw_moment += t * (m.pos_x_m * m.dir_y - m.pos_y_m * m.dir_x + m.yaw_gain);
    }

    // Демпфирование рыскания.
    const double r = state_.yaw_rate_rps;
    yaw_moment += -(p.yaw_damp_lin * r + p.yaw_damp_quad * r * std::fabs(r));

    // Суммарная сила: плоскость корпуса -> мир; плавучесть — по мировой вертикали.
    const double fx_body = thrust_x + drag_u;
    const double fy_body = thrust_y + drag_v;
    const double fx = fx_body * c - fy_body * s;
    const double fy = fx_body * s + fy_body * c;
    const double fz = drag_w + p.buoyancy_n;

    // Semi-implicit Euler: сначала скорости, затем позиции на новых скоростях.
    state_.vx_mps += (fx / p.mass_kg) * dt_s;
    state_.vy_mps += (fy / p.mass_kg) * dt_s;
    state_.vz_mps += (fz / p.mass_kg) * dt_s;
    state_.yaw_rate_rps += (yaw_moment / p.yaw_inertia_kgm2) * dt_s;

    state_.x_m += state_.vx_mps * dt_s;
    state_.y_m += state_.vy_mps * dt_s;
    state_.z_m += state_.vz_mps * dt_s;
    state_.yaw_rad = std::remainder(state_.yaw_rad + state_.yaw_rate_rps * dt_s,
                                    2.0 * std::numbers::pi);
}

}  // namespace blimp::sim
