#include "core/failsafe/failsafe.hpp"

namespace blimp::failsafe {

Action Monitor::update(const Inputs &in)
{
    // TODO: таймауты вместо мгновенной реакции.
    if (!in.rc_ok) {
        return Action::Kill;
    }
    if (!in.uwb_ok || !in.battery_ok) {
        return Action::Hold;
    }
    return Action::None;
}

}  // namespace blimp::failsafe
