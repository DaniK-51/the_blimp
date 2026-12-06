"""blimpnet: кодек кадра — Python-зеркало C++ ядра (src/core/net/).

Байт-в-байт совместимость с C++: одни и те же golden-векторы проверяются в
tests/test_net_golden.cpp и tools/blimpnet/tests/test_golden.py.

Кадр (little-endian):
    [0]     sync = 0xAA
    [1]     ver/flags: [7..6] версия (0), [5] need_ack, [4] fragment
    [2:4]   src (u16 LE)
    [4:6]   dst (u16 LE; 0xFFFF — broadcast)
    [6]     ttl
    [7]     type
    [8:10]  seq (u16 LE)
    [10]    len (0..240)
    [11:]   payload
    [11+len:13+len] crc16 (CRC-16/CCITT-FALSE, LE) по заголовку+payload

Спецификация: docs/p2p-network.md.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from enum import IntEnum

# Константы кадра (1:1 с src/core/net/net_types.hpp).
SYNC = 0xAA
MAX_PAYLOAD = 240
HEADER_LEN = 11
CRC_LEN = 2
MAX_FRAME_LEN = HEADER_LEN + MAX_PAYLOAD + CRC_LEN  # 253

OFF_SYNC = 0
OFF_VER_FLAGS = 1
OFF_SRC = 2
OFF_DST = 4
OFF_TTL = 6
OFF_TYPE = 7
OFF_SEQ = 8
OFF_LEN = 10

VERSION_SHIFT = 6
VERSION_MASK = 0xC0
FLAG_NEED_ACK = 0x20
FLAG_FRAGMENT = 0x10

NODE_BASE = 0x0000  # база/земля
NODE_BROADCAST = 0xFFFF  # всем
SEQ_INVALID = 0xFFFF


class MsgType(IntEnum):
    """Типы сообщений (см. таблицу в docs/p2p-network.md)."""

    HELLO = 0x01
    PING = 0x02
    PONG = 0x03
    ACK = 0x04
    TELEMETRY = 0x10
    COMMAND = 0x11
    MISSION = 0x12
    LOG = 0x20
    FILE_START = 0x30
    FILE_CHUNK = 0x31
    FILE_END = 0x32
    ECHO = 0x7E
    RESERVED = 0x7F


def crc16_ccitt_false(data: bytes) -> int:
    """CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, без отражения/xorout."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


@dataclass
class Frame:
    """Кадр blimpnet: поля 1:1 как на проводе."""

    ver_flags: int = 0
    src: int = 0
    dst: int = 0
    ttl: int = 0
    type: int = 0
    seq: int = 0
    payload: bytes = b""

    @property
    def len(self) -> int:  # noqa: A003 — имя поля на проводе
        return len(self.payload)

    @property
    def version(self) -> int:
        return (self.ver_flags & VERSION_MASK) >> VERSION_SHIFT

    @property
    def need_ack(self) -> bool:
        return bool(self.ver_flags & FLAG_NEED_ACK)

    @need_ack.setter
    def need_ack(self, on: bool) -> None:
        self.ver_flags |= FLAG_NEED_ACK if on else 0
        if not on:
            self.ver_flags &= ~FLAG_NEED_ACK & 0xFF

    @property
    def is_fragment(self) -> bool:
        return bool(self.ver_flags & FLAG_FRAGMENT)

    @is_fragment.setter
    def is_fragment(self, on: bool) -> None:
        self.ver_flags |= FLAG_FRAGMENT if on else 0
        if not on:
            self.ver_flags &= ~FLAG_FRAGMENT & 0xFF


def encode_frame(frame: Frame) -> bytes:
    """Кодирует кадр. ValueError: payload больше 240 байт."""
    if len(frame.payload) > MAX_PAYLOAD:
        raise ValueError(f"payload {len(frame.payload)} > {MAX_PAYLOAD}")
    head = bytearray(HEADER_LEN)
    head[OFF_SYNC] = SYNC
    head[OFF_VER_FLAGS] = frame.ver_flags & 0xFF
    head[OFF_SRC:OFF_SRC + 2] = frame.src.to_bytes(2, "little")
    head[OFF_DST:OFF_DST + 2] = frame.dst.to_bytes(2, "little")
    head[OFF_TTL] = frame.ttl & 0xFF
    head[OFF_TYPE] = frame.type & 0xFF
    head[OFF_SEQ:OFF_SEQ + 2] = frame.seq.to_bytes(2, "little")
    head[OFF_LEN] = len(frame.payload)
    body = bytes(head) + bytes(frame.payload)
    crc = crc16_ccitt_false(body)
    return body + crc.to_bytes(2, "little")


def decode_frame(data: bytes) -> Frame | None:
    """Декодирует готовый кадр (ESP-NOW/UDP-путь).

    None: мусор, несовпадение длины, ошибка CRC или версия != 0.
    Резервные биты ver/flags игнорируются.
    """
    if data is None or not isinstance(data, (bytes, bytearray)):
        return None
    data = bytes(data)
    if len(data) < HEADER_LEN + CRC_LEN or len(data) > MAX_FRAME_LEN:
        return None
    if data[OFF_SYNC] != SYNC:
        return None
    plen = data[OFF_LEN]
    if plen > MAX_PAYLOAD or HEADER_LEN + plen + CRC_LEN != len(data):
        return None
    body = data[:HEADER_LEN + plen]
    crc_wire = int.from_bytes(data[HEADER_LEN + plen:], "little")
    if crc16_ccitt_false(body) != crc_wire:
        return None
    ver_flags = data[OFF_VER_FLAGS]
    if (ver_flags & VERSION_MASK) >> VERSION_SHIFT != 0:
        return None
    return Frame(
        ver_flags=ver_flags,
        src=int.from_bytes(data[OFF_SRC:OFF_SRC + 2], "little"),
        dst=int.from_bytes(data[OFF_DST:OFF_DST + 2], "little"),
        ttl=data[OFF_TTL],
        type=data[OFF_TYPE],
        seq=int.from_bytes(data[OFF_SEQ:OFF_SEQ + 2], "little"),
        payload=data[HEADER_LEN:HEADER_LEN + plen],
    )


@dataclass
class ParserStats:
    bytes: int = 0  # noqa: A003 — байт подано
    frames_ok: int = 0
    crc_errors: int = 0
    length_errors: int = 0
    version_errors: int = 0
    junk_bytes: int = 0


class StreamParser:
    """Потоковый парсер (UART-путь): сборка кадров с resync после мусора.

    Зеркало Parser из src/core/net/net_codec.hpp: resync по sync-байту после
    любой ошибки CRC/длины, в том числе внутри отброшенного кадра.
    """

    def __init__(self) -> None:
        self._buf = bytearray()
        self.stats = ParserStats()

    def feed(self, data: bytes) -> list[Frame]:
        """Подаёт кусок потока; возвращает готовые кадры."""
        self._buf.extend(data)
        self.stats.bytes += len(data)
        frames: list[Frame] = []
        self._drain(frames)
        return frames

    def _drain(self, out: list[Frame]) -> None:
        """Разбор накопленного (как drain() в C++: после ошибки — resync и
        продолжение сканирования внутри того же вызова)."""
        buf = self._buf
        while True:
            # 1. Отбросить мусор до sync-байта.
            start = buf.find(bytes([SYNC]))
            if start < 0:
                self.stats.junk_bytes += len(buf)
                del buf[:]
                return
            if start > 0:
                self.stats.junk_bytes += start
                del buf[:start]
            if len(buf) < HEADER_LEN:
                return
            # 2. Длина payload из заголовка.
            plen = buf[OFF_LEN]
            if plen > MAX_PAYLOAD:
                self.stats.length_errors += 1
                del buf[:1]
                continue
            total = HEADER_LEN + plen + CRC_LEN
            if len(buf) < total:
                return
            # 3. CRC по заголовку+payload.
            body = bytes(buf[:HEADER_LEN + plen])
            crc_wire = int.from_bytes(buf[HEADER_LEN + plen:total], "little")
            if crc16_ccitt_false(body) != crc_wire:
                self.stats.crc_errors += 1
                del buf[:1]
                continue
            # 4. Валидный кадр.
            frame = decode_frame(bytes(buf[:total]))
            if frame is None:
                self.stats.version_errors += 1
                del buf[:1]
                continue
            del buf[:total]
            self.stats.frames_ok += 1
            out.append(frame)
