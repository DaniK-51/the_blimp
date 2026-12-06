#!/usr/bin/env python3
"""Golden-векторы blimpnet: вычисляются Python-кодеком и кросс-сверяются с
C++ ядром в tests/test_net_golden.cpp (байты обязаны совпадать).

Запуск: python3 tools/blimpnet/golden_vectors.py   (из корня репозитория)
"""

import os
import sys

_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if _ROOT not in sys.path:
    sys.path.insert(0, _ROOT)

from tools.blimpnet.codec import Frame, MsgType, encode_frame
from tools.blimpnet.frag import make_frag_payload

# Поля векторов — ДОЛЖНЫ совпадать с tests/test_net_golden.cpp и
# tools/blimpnet/tests/test_golden.py.

VECTOR_HELLO = {
    "ver_flags": 0x00,
    "src": 0x0001,
    "dst": 0xFFFF,
    "ttl": 8,
    "type": MsgType.HELLO,
    "seq": 0x0001,
    "payload": bytes([0x02, 0x01]),  # role=2, app_ver=1
}

VECTOR_COMMAND_ACKED = {
    "ver_flags": 0x20,  # need_ack
    "src": 0x1234,
    "dst": 0x0002,
    "ttl": 5,
    "type": MsgType.COMMAND,
    "seq": 0x0102,
    "payload": bytes([0xDE, 0xAD, 0xBE, 0xEF]),
}

VECTOR_MISSION_FRAGMENT = {
    # последний фрагмент idx=2 из total=3, чанк = 0xAA 0x55 (полный payload
    # кадра: [type][idx][total][chunk...]; не-последние чанки полной длины)
    "ver_flags": 0x10,  # fragment
    "src": 0x0007,
    "dst": 0x0003,
    "ttl": 4,
    "type": MsgType.MISSION,
    "seq": 0x0021,
    "payload": bytes([MsgType.MISSION, 2, 3, 0xAA, 0x55]),
}

VECTOR_ACK = {
    "ver_flags": 0x00,
    "src": 0x0002,
    "dst": 0x1234,
    "ttl": 5,
    "type": MsgType.ACK,
    "seq": 0x0102,  # эхо seq оригинала
    "payload": b"",
}


def _hex(data: bytes) -> str:
    return "".join(f"\\x{b:02x}" for b in data)


def main() -> None:
    for name, v in [
        ("HELLO", VECTOR_HELLO),
        ("COMMAND_ACKED", VECTOR_COMMAND_ACKED),
        ("MISSION_FRAGMENT", VECTOR_MISSION_FRAGMENT),
        ("ACK", VECTOR_ACK),
    ]:
        raw = encode_frame(Frame(**v))
        print(f"{name} golden (hex, {len(raw)} байт):")
        print(_hex(raw))
        print()

    # Справочно: payload фрагментов сообщения "123456789..." не нужен,
    # проверяем сам формат заголовка фрагмента.
    frag = make_frag_payload(MsgType.MISSION, bytes(range(240)), 1)
    print("FRAG_PAYLOAD idx=1 из 240 байт (hex):")
    print(_hex(frag))


if __name__ == "__main__":
    main()
