#include "test_framework.hpp"

#include "core/failsafe/failsafe.hpp"

using blimp::failsafe::Action;
using blimp::failsafe::Inputs;
using blimp::failsafe::Monitor;

TEST(all_ok_gives_none)
{
    Monitor mon;
    CHECK(mon.update(Inputs{}) == Action::None);
}

TEST(rc_loss_kills)
{
    Monitor mon;
    Inputs in;
    in.rc_ok = false;
    CHECK(mon.update(in) == Action::Kill);
}

TEST(uwb_or_battery_loss_holds)
{
    Monitor mon;
    Inputs in;
    in.uwb_ok = false;
    CHECK(mon.update(in) == Action::Hold);

    in = Inputs{};
    in.battery_ok = false;
    CHECK(mon.update(in) == Action::Hold);
}

int main()
{
    return testfw::run_all();
}
