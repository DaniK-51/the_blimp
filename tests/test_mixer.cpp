#include "test_framework.hpp"

#include "core/mixer/mixer.hpp"

using blimp::mixer::Axes;
using blimp::mixer::Mixer;

TEST(identity_matrix_passes_axes_through)
{
    // motor[i] = axis[i]: forward, roll, pitch, yaw.
    const float coeff[Mixer::kMotors][Mixer::kAxes] = {
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 0.0f, 1.0f},
    };
    Mixer mixer;
    mixer.set_matrix(coeff);

    Axes in;
    in.forward = 0.5f;
    in.roll = -0.25f;
    in.pitch = 1.0f;
    in.yaw = -1.0f;

    float out[Mixer::kMotors] = {};
    mixer.mix(in, out);

    CHECK_NEAR(out[0], 0.5f, 1e-6);
    CHECK_NEAR(out[1], -0.25f, 1e-6);
    CHECK_NEAR(out[2], 1.0f, 1e-6);
    CHECK_NEAR(out[3], -1.0f, 1e-6);
}

TEST(saturates_beyond_unit_range)
{
    // Сумма даёт больше 1 -> constrain до 1.
    const float coeff[Mixer::kMotors][Mixer::kAxes] = {
        {1.0f, 1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 0.0f, 0.0f},
    };
    Mixer mixer;
    mixer.set_matrix(coeff);

    Axes in;
    in.forward = 1.0f;
    in.roll = 1.0f;

    float out[Mixer::kMotors] = {};
    mixer.mix(in, out);

    for (int m = 0; m < Mixer::kMotors; ++m) {
        CHECK_NEAR(out[m], 1.0f, 1e-6);
    }

    // И симметрично в минус.
    in.forward = -1.0f;
    in.roll = -1.0f;
    mixer.mix(in, out);
    for (int m = 0; m < Mixer::kMotors; ++m) {
        CHECK_NEAR(out[m], -1.0f, 1e-6);
    }
}

TEST(zero_matrix_gives_zero_output)
{
    Mixer mixer;
    Axes in;
    in.forward = 1.0f;
    in.yaw = -1.0f;

    float out[Mixer::kMotors] = {1.0f, 1.0f, 1.0f, 1.0f};
    mixer.mix(in, out);
    for (int m = 0; m < Mixer::kMotors; ++m) {
        CHECK_NEAR(out[m], 0.0f, 1e-6);
    }
}

int main()
{
    return testfw::run_all();
}
