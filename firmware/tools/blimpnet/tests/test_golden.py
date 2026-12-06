"""Golden-векторы blimpnet: байты обязаны совпадать с C++ ядром.

Константы — ДОЛЖНЫ быть идентичны tests/test_net_golden.cpp (тот же стиль,
что у MAVLink: один и тот же кадр проверяется в обоих стеках). Регенерация:
python3 tools/blimpnet/golden_vectors.py.
"""

import unittest

from tools.blimpnet.codec import (
    Frame,
    MsgType,
    StreamParser,
    decode_frame,
    encode_frame,
)
from tools.blimpnet.frag import parse_frag_payload

# VECTOR_HELLO: src=0x0001, dst=broadcast, ttl=8, type=HELLO, seq=1,
# payload=[role=2, app_ver=1].
GOLDEN_HELLO = bytes.fromhex("aa 00 01 00 ff ff 08 01 01 00 02 02 01 1c 95")

# VECTOR_COMMAND_ACKED: need_ack, src=0x1234, dst=0x0002, ttl=5, type=COMMAND,
# seq=0x0102, payload=DE AD BE EF.
GOLDEN_COMMAND_ACKED = bytes.fromhex(
    "aa 20 34 12 02 00 05 11 02 01 04 de ad be ef 57 ba")

# VECTOR_MISSION_FRAGMENT: fragment, src=0x0007, dst=0x0003, ttl=4,
# type=MISSION, seq=0x0021, payload=[type=0x12][idx=2][total=3][AA 55]
# (последний фрагмент — короткий чанк допустим).
GOLDEN_MISSION_FRAGMENT = bytes.fromhex(
    "aa 10 07 00 03 00 04 12 21 00 05 12 02 03 aa 55 82 05")

# VECTOR_ACK: src=0x0002, dst=0x1234, ttl=5, type=ACK, seq=0x0102 (эхо seq
# оригинала), payload пуст.
GOLDEN_ACK = bytes.fromhex("aa 00 02 00 34 12 05 04 02 01 00 fd 8e")


class TestGoldenEncode(unittest.TestCase):
    def test_hello(self):
        f = Frame(src=0x0001, dst=0xFFFF, ttl=8, type=MsgType.HELLO, seq=0x0001,
                  payload=bytes([0x02, 0x01]))
        self.assertEqual(encode_frame(f), GOLDEN_HELLO)

    def test_command_acked(self):
        f = Frame(ver_flags=0x20, src=0x1234, dst=0x0002, ttl=5,
                  type=MsgType.COMMAND, seq=0x0102,
                  payload=bytes([0xDE, 0xAD, 0xBE, 0xEF]))
        self.assertEqual(encode_frame(f), GOLDEN_COMMAND_ACKED)

    def test_mission_fragment(self):
        f = Frame(ver_flags=0x10, src=0x0007, dst=0x0003, ttl=4,
                  type=MsgType.MISSION, seq=0x0021,
                  payload=bytes([MsgType.MISSION, 2, 3, 0xAA, 0x55]))
        self.assertEqual(encode_frame(f), GOLDEN_MISSION_FRAGMENT)

    def test_ack(self):
        f = Frame(src=0x0002, dst=0x1234, ttl=5, type=MsgType.ACK, seq=0x0102)
        self.assertEqual(encode_frame(f), GOLDEN_ACK)


class TestGoldenDecode(unittest.TestCase):
    def test_hello(self):
        f = decode_frame(GOLDEN_HELLO)
        self.assertIsNotNone(f)
        self.assertEqual(f.src, 0x0001)
        self.assertEqual(f.dst, 0xFFFF)
        self.assertEqual(f.ttl, 8)
        self.assertEqual(f.type, MsgType.HELLO)
        self.assertEqual(f.seq, 0x0001)
        self.assertEqual(f.payload, bytes([0x02, 0x01]))

    def test_command_acked(self):
        f = decode_frame(GOLDEN_COMMAND_ACKED)
        self.assertIsNotNone(f)
        self.assertTrue(f.need_ack)
        self.assertFalse(f.is_fragment)
        self.assertEqual(f.src, 0x1234)
        self.assertEqual(f.dst, 0x0002)
        self.assertEqual(f.type, MsgType.COMMAND)
        self.assertEqual(f.seq, 0x0102)
        self.assertEqual(f.payload, bytes([0xDE, 0xAD, 0xBE, 0xEF]))

    def test_mission_fragment(self):
        f = decode_frame(GOLDEN_MISSION_FRAGMENT)
        self.assertIsNotNone(f)
        self.assertTrue(f.is_fragment)
        self.assertFalse(f.need_ack)
        self.assertEqual(f.src, 0x0007)
        self.assertEqual(f.dst, 0x0003)
        self.assertEqual(f.type, MsgType.MISSION)
        self.assertEqual(f.seq, 0x0021)
        fh = parse_frag_payload(f)
        self.assertIsNotNone(fh)
        self.assertEqual(fh.type, MsgType.MISSION)
        self.assertEqual(fh.idx, 2)
        self.assertEqual(fh.total, 3)
        self.assertEqual(fh.chunk, bytes([0xAA, 0x55]))

    def test_ack(self):
        f = decode_frame(GOLDEN_ACK)
        self.assertIsNotNone(f)
        self.assertEqual(f.type, MsgType.ACK)
        self.assertEqual(f.src, 0x0002)
        self.assertEqual(f.dst, 0x1234)
        self.assertEqual(f.seq, 0x0102)
        self.assertEqual(f.payload, b"")


class TestGoldenStream(unittest.TestCase):
    def test_stream_with_garbage_and_trailing_sync(self):
        # Те же байты вперемешку с мусором (как в tests/test_net_golden.cpp).
        stream = b"\x00\x7e" + GOLDEN_HELLO + GOLDEN_ACK + b"\xaa"
        parser = StreamParser()
        frames = parser.feed(stream)
        self.assertEqual(len(frames), 2)
        self.assertEqual(frames[0].type, MsgType.HELLO)
        self.assertEqual(frames[1].type, MsgType.ACK)
        self.assertEqual(parser.stats.junk_bytes, 2)


if __name__ == "__main__":
    unittest.main()
