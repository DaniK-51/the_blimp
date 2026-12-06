// Golden-векторы blimpnet: байты вычислены Python-зеркалом
// (tools/blimpnet/golden_vectors.py) и ДОЛЖНЫ совпадать с
// tools/blimpnet/tests/test_golden.py — одна и та же константа кадра
// проверяется в обоих стеках (стиль test_mavlink_dialect.cpp).
//
// Если C++ и Python разойдутся — один из двух тестов упадёт.

#include "test_framework.hpp"

#include "core/net/net.hpp"

#include <cstring>

using namespace blimp::net;

namespace {

// VECTOR_HELLO: src=0x0001, dst=broadcast, ttl=8, type=HELLO, seq=1,
// payload=[role=2, app_ver=1].
const uint8_t kGoldenHello[] = {
    0xAA, 0x00, 0x01, 0x00, 0xFF, 0xFF, 0x08, 0x01, 0x01, 0x00, 0x02,
    0x02, 0x01, 0x1C, 0x95,
};

// VECTOR_COMMAND_ACKED: need_ack, src=0x1234, dst=0x0002, ttl=5, type=COMMAND,
// seq=0x0102, payload=DE AD BE EF.
const uint8_t kGoldenCommandAcked[] = {
    0xAA, 0x20, 0x34, 0x12, 0x02, 0x00, 0x05, 0x11, 0x02, 0x01, 0x04,
    0xDE, 0xAD, 0xBE, 0xEF, 0x57, 0xBA,
};

// VECTOR_MISSION_FRAGMENT: fragment, src=0x0007, dst=0x0003, ttl=4,
// type=MISSION, seq=0x0021, payload=[type=0x12][idx=2][total=3][AA 55]
// (последний фрагмент — короткий чанк допустим).
const uint8_t kGoldenMissionFragment[] = {
    0xAA, 0x10, 0x07, 0x00, 0x03, 0x00, 0x04, 0x12, 0x21, 0x00, 0x05,
    0x12, 0x02, 0x03, 0xAA, 0x55, 0x82, 0x05,
};

// VECTOR_ACK: src=0x0002, dst=0x1234, ttl=5, type=ACK, seq=0x0102 (эхо
// seq оригинала), payload пуст.
const uint8_t kGoldenAck[] = {
    0xAA, 0x00, 0x02, 0x00, 0x34, 0x12, 0x05, 0x04, 0x02, 0x01, 0x00,
    0xFD, 0x8E,
};

size_t encode_checked(const Frame &f, const uint8_t *golden, size_t golden_len)
{
    uint8_t buf[kMaxFrameLen];
    const size_t n = encode_frame(f, buf, sizeof buf);
    CHECK(n == golden_len);
    CHECK(n == 0 || std::memcmp(buf, golden, golden_len) == 0);
    return n;
}

}  // namespace

TEST(golden_hello_encode)
{
    Frame f;
    f.src = 0x0001;
    f.dst = kNodeBroadcast;
    f.ttl = 8;
    f.type = kMsgHello;
    f.seq = 0x0001;
    f.len = 2;
    f.payload[0] = 0x02;  // role
    f.payload[1] = 0x01;  // app_ver
    encode_checked(f, kGoldenHello, sizeof kGoldenHello);
}

TEST(golden_command_acked_encode)
{
    Frame f;
    f.ver_flags = kFlagNeedAck;
    f.src = 0x1234;
    f.dst = 0x0002;
    f.ttl = 5;
    f.type = kMsgCommand;
    f.seq = 0x0102;
    f.len = 4;
    f.payload[0] = 0xDE;
    f.payload[1] = 0xAD;
    f.payload[2] = 0xBE;
    f.payload[3] = 0xEF;
    encode_checked(f, kGoldenCommandAcked, sizeof kGoldenCommandAcked);
}

TEST(golden_mission_fragment_encode)
{
    Frame f;
    f.ver_flags = kFlagFragment;
    f.src = 0x0007;
    f.dst = 0x0003;
    f.ttl = 4;
    f.type = kMsgMission;
    f.seq = 0x0021;
    f.len = 5;
    f.payload[0] = 0x12;  // type (эхо)
    f.payload[1] = 0x02;  // idx (последний)
    f.payload[2] = 0x03;  // total
    f.payload[3] = 0xAA;
    f.payload[4] = 0x55;
    encode_checked(f, kGoldenMissionFragment, sizeof kGoldenMissionFragment);
}

TEST(golden_ack_encode)
{
    Frame f;
    f.src = 0x0002;
    f.dst = 0x1234;
    f.ttl = 5;
    f.type = kMsgAck;
    f.seq = 0x0102;
    f.len = 0;
    encode_checked(f, kGoldenAck, sizeof kGoldenAck);
}

TEST(golden_vectors_decode)
{
    Frame f;

    CHECK(decode_frame(kGoldenHello, sizeof kGoldenHello, &f));
    CHECK(f.src == 0x0001);
    CHECK(f.dst == kNodeBroadcast);
    CHECK(f.ttl == 8);
    CHECK(f.type == kMsgHello);
    CHECK(f.seq == 0x0001);
    CHECK(f.len == 2);
    CHECK(f.payload[0] == 0x02 && f.payload[1] == 0x01);

    CHECK(decode_frame(kGoldenCommandAcked, sizeof kGoldenCommandAcked, &f));
    CHECK(f.need_ack());
    CHECK(!f.is_fragment());
    CHECK(f.src == 0x1234);
    CHECK(f.dst == 0x0002);
    CHECK(f.type == kMsgCommand);
    CHECK(f.seq == 0x0102);
    CHECK(f.len == 4);
    CHECK(f.payload[0] == 0xDE && f.payload[3] == 0xEF);

    CHECK(decode_frame(kGoldenMissionFragment, sizeof kGoldenMissionFragment, &f));
    CHECK(f.is_fragment());
    CHECK(!f.need_ack());
    CHECK(f.src == 0x0007);
    CHECK(f.dst == 0x0003);
    CHECK(f.type == kMsgMission);
    CHECK(f.seq == 0x0021);
    CHECK(f.len == 5);
    FragHeader fh;
    CHECK(parse_frag_payload(f, &fh));
    CHECK(fh.type == kMsgMission);
    CHECK(fh.idx == 2);
    CHECK(fh.total == 3);
    CHECK(fh.chunk_len == 2);
    CHECK(fh.chunk != nullptr && fh.chunk[0] == 0xAA && fh.chunk[1] == 0x55);

    CHECK(decode_frame(kGoldenAck, sizeof kGoldenAck, &f));
    CHECK(f.type == kMsgAck);
    CHECK(f.src == 0x0002);
    CHECK(f.dst == 0x1234);
    CHECK(f.seq == 0x0102);
    CHECK(f.len == 0);
}

TEST(golden_vectors_through_stream_parser)
{
    // Те же байты, но вперемешку с мусором и порванные на куски — потоковый
    // путь (UART) обязан собрать ровно эти кадры.
    uint8_t stream[3 * kMaxFrameLen];
    size_t n = 0;
    stream[n++] = 0x00;  // мусор перед первым кадром
    stream[n++] = 0x7E;
    std::memcpy(stream + n, kGoldenHello, sizeof kGoldenHello);
    n += sizeof kGoldenHello;
    std::memcpy(stream + n, kGoldenAck, sizeof kGoldenAck);
    n += sizeof kGoldenAck;
    stream[n++] = 0xAA;  // оборванный sync в конце

    Parser p;
    for (size_t i = 0; i < n; ++i) {
        p.feed(stream[i]);
    }

    Frame f;
    CHECK(p.pop(&f));
    CHECK(f.type == kMsgHello);
    CHECK(p.pop(&f));
    CHECK(f.type == kMsgAck);
    CHECK(!p.pop(&f));
    CHECK(p.stats().junk_bytes == 2);
}

int main()
{
    return testfw::run_all();
}
