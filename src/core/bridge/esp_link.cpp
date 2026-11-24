#include "core/bridge/esp_link.hpp"

#include <cstring>

namespace blimp::esp_link {
namespace {

uint8_t crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0;
    while (len--) {
        crc ^= *data++;
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07)
                               : static_cast<uint8_t>(crc << 1);
        }
    }
    return crc;
}

void put_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

uint16_t get_u16_le(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

void put_f32_le(uint8_t *p, float v)
{
    std::memcpy(p, &v, sizeof(v));  // целевые платы little-endian
}

float get_f32_le(const uint8_t *p)
{
    float v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void decode_position(const uint8_t *payload, Position &out)
{
    out.x_m = get_f32_le(payload + 0);
    out.y_m = get_f32_le(payload + 4);
    out.z_m = get_f32_le(payload + 8);
    out.age_ms = get_u16_le(payload + 12);
    out.valid = payload[14] != 0;
}

}  // namespace

size_t encode_position(const Position &p, uint8_t *out, size_t cap)
{
    const size_t frame_len = 1 + 1 + 1 + kPositionPayload + 1;
    if (cap < frame_len) {
        return 0;
    }
    uint8_t *payload = out + 3;
    put_f32_le(payload + 0, p.x_m);
    put_f32_le(payload + 4, p.y_m);
    put_f32_le(payload + 8, p.z_m);
    put_u16_le(payload + 12, p.age_ms);
    payload[14] = p.valid ? 1 : 0;

    out[0] = kSync;
    out[1] = static_cast<uint8_t>(kPositionPayload);
    out[2] = static_cast<uint8_t>(MsgType::Position);
    out[3 + kPositionPayload] = crc8(out + 1, 2 + kPositionPayload);
    return frame_len;
}

bool Parser::feed(uint8_t byte)
{
    if (!in_frame_) {
        if (byte == kSync) {
            in_frame_ = true;
            idx_ = 0;
        }
        return false;
    }

    buf_[idx_++] = byte;

    // buf_: [len][type][payload...][crc]
    const uint8_t len = buf_[0];
    if (idx_ == 1 && (len == 0 || len > kMaxPayload)) {
        ++bad_;
        in_frame_ = false;
        return false;
    }

    const size_t frame_len = 2 + len + 1;
    if (idx_ < frame_len) {
        return false;
    }

    // Кадр накоплен — проверяем CRC.
    in_frame_ = false;
    if (crc8(buf_, 2 + len) != buf_[2 + len]) {
        ++bad_;
        return false;
    }

    const uint8_t type = buf_[1];
    if (type == static_cast<uint8_t>(MsgType::Position) && len == kPositionPayload) {
        decode_position(buf_ + 2, position_);
        ++ok_;
        return true;
    }
    // Неизвестный тип с валидной CRC — игнорируем, не ошибка.
    return false;
}

void Parser::reset()
{
    in_frame_ = false;
    idx_ = 0;
}

}  // namespace blimp::esp_link
