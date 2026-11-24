#include "test_framework.hpp"

#include "core/bridge/esp_link.hpp"

using blimp::esp_link::Parser;
using blimp::esp_link::Position;

namespace {

// Кодирует тестовую позицию, возвращает размер кадра.
size_t make_frame(float x, uint8_t *frame, size_t cap, bool valid = true)
{
    Position p;
    p.x_m = x;
    p.valid = valid;
    return blimp::esp_link::encode_position(p, frame, cap);
}

}  // namespace

TEST(encode_then_parse_roundtrip)
{
    Position p;
    p.x_m = 1.25f;
    p.y_m = -3.5f;
    p.z_m = 0.75f;
    p.age_ms = 42;
    p.valid = true;

    uint8_t frame[64];
    const size_t n = blimp::esp_link::encode_position(p, frame, sizeof(frame));
    CHECK(n > 0);

    Parser parser;
    bool got = false;
    for (size_t i = 0; i < n; ++i) {
        got = parser.feed(frame[i]);
    }

    CHECK(got);
    CHECK(parser.frames_ok() == 1);
    CHECK(parser.frames_bad() == 0);
    CHECK_NEAR(parser.position().x_m, 1.25f, 1e-6);
    CHECK_NEAR(parser.position().y_m, -3.5f, 1e-6);
    CHECK_NEAR(parser.position().z_m, 0.75f, 1e-6);
    CHECK(parser.position().age_ms == 42);
    CHECK(parser.position().valid);
}

TEST(ignores_garbage_outside_frames)
{
    uint8_t frame[64];
    const size_t n = make_frame(2.0f, frame, sizeof(frame));

    Parser parser;
    CHECK(!parser.feed(0x00));
    CHECK(!parser.feed(0x13));

    bool got = false;
    for (size_t i = 0; i < n; ++i) {
        got = parser.feed(frame[i]) || got;
    }
    CHECK(got);
    CHECK(parser.frames_ok() == 1);
    CHECK_NEAR(parser.position().x_m, 2.0f, 1e-6);
}

TEST(rejects_invalid_length_and_resyncs)
{
    uint8_t frame[64];
    const size_t n = make_frame(3.0f, frame, sizeof(frame));

    Parser parser;
    CHECK(!parser.feed(0xAA));   // ложный sync
    CHECK(!parser.feed(0xFF));   // len > kMaxPayload -> ошибка, resync
    CHECK(parser.frames_bad() == 1);

    bool got = false;
    for (size_t i = 0; i < n; ++i) {
        got = parser.feed(frame[i]) || got;
    }
    CHECK(got);
    CHECK(parser.frames_ok() == 1);
}

TEST(recovers_after_false_sync)
{
    uint8_t frame[64];
    const size_t n = make_frame(7.0f, frame, sizeof(frame));

    Parser parser;
    CHECK(!parser.feed(0xAA));   // ложный sync
    CHECK(!parser.feed(0x13));   // правдоподобная длина (19) — «кадр» поглотит данные
    for (size_t i = 0; i < n; ++i) {
        parser.feed(frame[i]);   // уходит в ложный кадр
    }
    // Добиваем ложный кадр до конца — CRC не сойдётся, парсер рассинхронизируется.
    CHECK(!parser.feed(0x5A));
    CHECK(!parser.feed(0x5A));
    CHECK(!parser.feed(0x5A));
    CHECK(parser.frames_bad() == 1);
    CHECK(parser.frames_ok() == 0);

    // Следующий валидный кадр парсится.
    bool got = false;
    for (size_t i = 0; i < n; ++i) {
        got = parser.feed(frame[i]) || got;
    }
    CHECK(got);
    CHECK(parser.frames_ok() == 1);
    CHECK_NEAR(parser.position().x_m, 7.0f, 1e-6);
}

TEST(rejects_corrupted_crc_then_resyncs)
{
    uint8_t frame[64];
    const size_t n = make_frame(5.0f, frame, sizeof(frame));

    Parser parser;
    bool got = false;
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = frame[i];
        if (i == n - 1) {
            b ^= 0xFF;  // портим CRC
        }
        got = parser.feed(b) || got;
    }
    CHECK(!got);
    CHECK(parser.frames_ok() == 0);
    CHECK(parser.frames_bad() == 1);

    for (size_t i = 0; i < n; ++i) {
        got = parser.feed(frame[i]) || got;
    }
    CHECK(got);
    CHECK(parser.frames_ok() == 1);
}

TEST(partial_frame_survives_between_calls)
{
    uint8_t frame[64];
    const size_t n = make_frame(1.5f, frame, sizeof(frame));

    Parser parser;
    bool got = false;
    for (size_t i = 0; i < n; ++i) {
        // Состояние парсера сохраняется между вызовами feed().
        got = parser.feed(frame[i]) || got;
    }
    CHECK(got);
    CHECK(parser.frames_ok() == 1);
    CHECK_NEAR(parser.position().x_m, 1.5f, 1e-6);
}

TEST(encode_rejects_small_buffer)
{
    Position p;
    uint8_t frame[8];
    CHECK(blimp::esp_link::encode_position(p, frame, sizeof(frame)) == 0);
}

int main()
{
    return testfw::run_all();
}
