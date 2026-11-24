#pragma once

#include <cstddef>
#include <cstdint>

namespace blimp::esp_link {

// Протокол ESP → FC по UART: см. docs/protocol-esp-fc.md
//
// Кадр:
//   [0xAA][len][type][payload ...][crc8]
//   - len    — длина payload (1..kMaxPayload);
//   - crc8   — poly 0x07, init 0x00, по байтам len, type, payload.
// Парсер устойчив к мусору и рассинхрону: после ошибки ищет следующий sync.

inline constexpr uint8_t kSync = 0xAA;
inline constexpr size_t kMaxPayload = 32;

enum class MsgType : uint8_t {
    Position = 0x01,
};

// Позиция UWB-метки в локальных координатах зала (метры).
struct Position {
    float x_m = 0.0f;
    float y_m = 0.0f;
    float z_m = 0.0f;
    uint16_t age_ms = 0;  // возраст данных на момент отправки ESP
    bool valid = false;   // есть ли валидный UWB-фикс
};

// Размер payload кадра Position.
inline constexpr size_t kPositionPayload = 3 * sizeof(float) + sizeof(uint16_t) + 1;

// Кодирует кадр Position в out. Возвращает размер кадра или 0, если буфера
// не хватает. Используется на стороне ESP и в тестах.
size_t encode_position(const Position &p, uint8_t *out, size_t cap);

// Потоковый парсер FC-стороны.
class Parser {
public:
    // Скармливает один байт. true — накоплен и провалидирован кадр Position
    // (позиция обновилась в position()).
    bool feed(uint8_t byte);

    const Position &position() const { return position_; }
    uint32_t frames_ok() const { return ok_; }   // валидные кадры Position
    uint32_t frames_bad() const { return bad_; } // ошибки формата/CRC

    void reset();

private:
    static constexpr size_t kFrameBuf = 2 + kMaxPayload + 1;  // len + type + payload + crc

    uint8_t buf_[kFrameBuf] = {};
    size_t idx_ = 0;
    Position position_ = {};
    uint32_t ok_ = 0;
    uint32_t bad_ = 0;
    bool in_frame_ = false;
};

}  // namespace blimp::esp_link
