#pragma once

#include <cstdint>

namespace blimp::failsafe {

// Состояние входов безопасности (обновляются интеграционным слоем).
struct Inputs {
    bool rc_ok = true;       // связь с пультом (CRSF) жива
    bool uwb_ok = true;      // свежая валидная позиция от ESP
    bool battery_ok = true;  // напряжение в норме
};

enum class Action : uint8_t {
    None,   // штатная работа
    Hold,   // потеря UWB — удержаться/снизить активность
    Kill,   // потеря RC / критическая ситуация — моторы в ноль
};

// Мониторинг безопасности.
// TODO: реализовать таймауты (сколько времени вход «плохой» до реакции),
// приоритеты событий, деградацию по батарее.
class Monitor {
public:
    Action update(const Inputs &in);

private:
    // TODO: таймеры дебаунса/таймаутов.
};

}  // namespace blimp::failsafe
