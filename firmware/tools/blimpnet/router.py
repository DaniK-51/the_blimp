"""blimpnet: роутер — flood+дедуп, ACK/повторы, фрагментация, соседи.

Python-зеркало src/core/net/net_router.hpp (семантика 1:1): те же сценарии
работают на базе/во флоте, что и на борту. Спецификация: docs/p2p-network.md.

Модель: flood-маршрутизация; кадр с dst != свой форвардится всем соседям с
ttl-1; копия (src, seq) не доставляется приложению. Повтор кадра с need_ack
форвардится и пере-ACK'ается (иначе ретрансмиссия не пройдёт через дедуп-реле
— end-to-end надёжность multi-hop сломается). need_ack: получатель шлёт ACK
(эхо seq); отправитель повторяет до ACK (3 передачи x 500 мс по умолчанию).
"""

from __future__ import annotations

import time as _time
from dataclasses import dataclass

from .codec import (
    FLAG_FRAGMENT,
    FLAG_NEED_ACK,
    MAX_PAYLOAD,
    NODE_BROADCAST,
    SEQ_INVALID,
    Frame,
    MsgType,
    StreamParser,
    decode_frame,
    encode_frame,
)
from .frag import (
    MAX_FRAGMENTS,
    MAX_MESSAGE_LEN,
    Message,
    Reassembler,
    frag_count,
    make_frag_payload,
    parse_frag_payload,
)

# 1:1 с src/core/net/net_router.hpp.
MAX_PENDING = 8
MAX_NEIGHBORS = 16
DEDUP_CACHE_SIZE = 32
NEIGHBOR_TIMEOUT_MS = 15000


@dataclass
class NetConfig:
    """Конфигурация узла."""

    node_id: int = NODE_BROADCAST  # уникален в сети (не 0xFFFF!)
    ttl: int = 8                   # стартовый TTL исходящих кадров
    ack_attempts: int = 3          # всего передач кадра с need_ack (>=1)
    ack_timeout_ms: int = 500      # пауза между повторами


@dataclass
class Neighbor:
    node_id: int = 0
    role: int = 0
    app_ver: int = 0
    hops: int = 0                  # ttl-подсказка: 0 — прямой сосед
    last_seen_ms: int = 0
    hello_count: int = 0


@dataclass
class NetStats:
    rx_frames: int = 0
    tx_frames: int = 0
    tx_errors: int = 0
    delivered: int = 0
    forwarded: int = 0
    dup_dropped: int = 0
    ttl_dropped: int = 0
    own_dropped: int = 0
    crc_errors: int = 0
    retransmits: int = 0
    acked: int = 0
    ack_sent: int = 0
    send_failed: int = 0
    frag_sent: int = 0
    frag_reassembled: int = 0
    frag_dropped: int = 0


class Router:
    """Узел blimpnet: приём (байты/кадры), передача, повторы, соседи.

    Транспорт — любой объект с методом send_frame(frame: bytes) -> bool
    (см. transports.py / memnet.py). Доставка приложению — списком из
    on_bytes()/on_frame() (зеркало callback-стиля C++ для удобства Python).
    """

    def __init__(self, cfg: NetConfig, transport) -> None:
        self.cfg = cfg
        self._transport = transport
        self._parser = StreamParser()
        self._reassembler = Reassembler()
        self._seen: dict[tuple[int, int], int] = {}  # (src, seq) -> stamp
        self._seen_stamp = 0
        self._pending: list[dict] = []
        self._neighbors: dict[int, Neighbor] = {}
        self._seq = 0
        self._now_ms = 0
        self.stats = NetStats()

    # ==================== Передача ====================

    def send(self, dst: int, msg_type: int, payload: bytes = b"",
             need_ack: bool = False) -> int:
        """Отправляет сообщение (<= 240 байт) всем соседям (flood).

        Возвращает seq кадра или SEQ_INVALID (нет места под ACK/длина).
        Для broadcast need_ack игнорируется (ACK'али бы все получатели).
        """
        payload = bytes(payload)
        if len(payload) > MAX_PAYLOAD:
            return SEQ_INVALID
        ack = need_ack and dst != NODE_BROADCAST
        if ack and len(self._pending) >= MAX_PENDING:
            self.stats.send_failed += 1
            return SEQ_INVALID
        frame = Frame(
            ver_flags=FLAG_NEED_ACK if ack else 0,
            src=self.cfg.node_id,
            dst=dst,
            ttl=self.cfg.ttl,
            type=msg_type,
            seq=self._take_seq(),
            payload=payload,
        )
        raw = encode_frame(frame)
        if ack:
            self._start_pending(dst, frame.seq, raw)
        self._transmit(raw)
        return frame.seq

    def send_long(self, dst: int, msg_type: int, payload: bytes,
                  need_ack: bool = False) -> int:
        """Длинное сообщение (до 1024 байт): фрагментация. need_ack — каждый
        фрагмент со своим ACK. Возвращает seq последнего фрагмента."""
        payload = bytes(payload)
        if len(payload) <= MAX_PAYLOAD:
            return self.send(dst, msg_type, payload, need_ack)
        if not payload or len(payload) > MAX_MESSAGE_LEN:
            return SEQ_INVALID
        total = frag_count(len(payload))
        if total > MAX_FRAGMENTS:
            return SEQ_INVALID
        ack = need_ack and dst != NODE_BROADCAST
        if ack and len(self._pending) + total > MAX_PENDING:
            self.stats.send_failed += 1
            return SEQ_INVALID
        last_seq = SEQ_INVALID
        for idx in range(total):
            frame = Frame(
                ver_flags=(FLAG_NEED_ACK if ack else 0) | FLAG_FRAGMENT,
                src=self.cfg.node_id,
                dst=dst,
                ttl=self.cfg.ttl,
                type=msg_type,
                seq=self._take_seq(),
                payload=make_frag_payload(msg_type, payload, idx),
            )
            raw = encode_frame(frame)
            if ack:
                self._start_pending(dst, frame.seq, raw)
            self._transmit(raw)
            self.stats.frag_sent += 1
            last_seq = frame.seq
        return last_seq

    def send_hello(self, role: int, app_ver: int) -> int:
        """HELLO (broadcast): «я тут, моя роль/версия»."""
        return self.send(NODE_BROADCAST, MsgType.HELLO, bytes([role & 0xFF, app_ver & 0xFF]))

    # ==================== Приём ====================

    def on_bytes(self, data: bytes) -> list[Message]:
        """Побайтовый фид (UART-поток): возвращает доставленные сообщения."""
        frames = self._parser.feed(data)
        out: list[Message] = []
        for frame in frames:
            self._process_frame(frame, out)
        self.stats.crc_errors = self._parser.stats.crc_errors
        return out

    def on_frame(self, data: bytes) -> list[Message]:
        """Покадровый фид (ESP-NOW/UDP): один готовый кадр blimpnet."""
        frame = decode_frame(data)
        if frame is None:
            self.stats.crc_errors += 1
            return []
        out: list[Message] = []
        self._process_frame(frame, out)
        return out

    # ==================== Время ====================

    def tick(self, now_ms: int | None = None) -> None:
        """Тик времени: ретрансмиссии, протухание соседей и сборок.

        now_ms=None — монотонные миллисекунды (time.monotonic).
        """
        if now_ms is None:
            now_ms = int(_time.monotonic() * 1000)
        self._now_ms = now_ms
        for p in list(self._pending):
            if not self._time_reached(now_ms, p["deadline_ms"]):
                continue
            if p["retries_left"] > 0:
                p["retries_left"] -= 1
                p["deadline_ms"] = now_ms + self.cfg.ack_timeout_ms
                self._transmit(p["frame"])
                self.stats.retransmits += 1
            else:
                self._pending.remove(p)
                self.stats.send_failed += 1
        self._reassembler.tick(now_ms)
        for node_id in [k for k, n in self._neighbors.items()
                        if now_ms - n.last_seen_ms > NEIGHBOR_TIMEOUT_MS]:
            del self._neighbors[node_id]

    # ==================== Состояние/отладка ====================

    def neighbors(self) -> list[Neighbor]:
        """Соседи из HELLO (для статуса/отладки)."""
        return sorted(self._neighbors.values(), key=lambda n: n.node_id)

    def pending_count(self) -> int:
        return len(self._pending)

    # ==================== Внутренняя кухня (1:1 с C++) ====================

    def _process_frame(self, f: Frame, out: list[Message]) -> None:
        self.stats.rx_frames += 1

        if f.src == self.cfg.node_id:
            self.stats.own_dropped += 1  # собственный кадр, вернувшийся петлёй
            return
        if f.ttl == 0:
            self.stats.ttl_dropped += 1
            return

        to_self = f.dst == self.cfg.node_id
        broadcast = f.dst == NODE_BROADCAST

        # ACK на свой кадр: закрыть повтор, не доставлять и не форвардить.
        if f.type == MsgType.ACK and to_self:
            self._mark_seen(f.src, f.seq)
            self._on_ack(f)
            return

        if self._seen_key(f.src, f.seq):
            self.stats.dup_dropped += 1
            # Дубликат — но повтор need_ack: пере-ACK / форвард (см. док).
            if f.need_ack:
                if to_self:
                    self._send_ack(f)
                else:
                    self._forward(f)
            return
        self._mark_seen(f.src, f.seq)

        if f.type == MsgType.HELLO:
            self._note_hello(f)

        if to_self or broadcast:
            if to_self and f.need_ack:
                self._send_ack(f)
            if f.type == MsgType.HELLO:
                pass  # потребляется роутером (таблица соседей)
            elif f.is_fragment:
                fh = parse_frag_payload(f)
                if fh is None:
                    self.stats.frag_dropped += 1
                    return  # битый фрагмент никому не нужен
                msg = self._reassembler.push(f, self._now_ms)
                if msg is not None:
                    out.append(msg)
                    self.stats.delivered += 1
                    self.stats.frag_reassembled += 1
            else:
                out.append(Message(src=f.src, dst=f.dst, type=f.type, seq=f.seq,
                                   was_fragmented=False, data=bytes(f.payload)))
                self.stats.delivered += 1
        if not to_self:
            self._forward(f)  # чужой или broadcast — дальше по сети

    def _forward(self, f: Frame) -> None:
        if f.ttl <= 1:
            self.stats.ttl_dropped += 1
            return
        g = Frame(ver_flags=f.ver_flags, src=f.src, dst=f.dst, ttl=f.ttl - 1,
                  type=f.type, seq=f.seq, payload=bytes(f.payload))
        if self._transmit(encode_frame(g)):
            self.stats.forwarded += 1

    def _send_ack(self, f: Frame) -> None:
        ack = Frame(src=self.cfg.node_id, dst=f.src, ttl=self.cfg.ttl,
                    type=MsgType.ACK, seq=f.seq)
        if self._transmit(encode_frame(ack)):
            self.stats.ack_sent += 1

    def _on_ack(self, f: Frame) -> None:
        for p in list(self._pending):
            if p["dst"] == f.src and p["seq"] == f.seq:
                self._pending.remove(p)
                self.stats.acked += 1
                return

    def _note_hello(self, f: Frame) -> None:
        if f.len < 2:
            return
        n = self._neighbors.setdefault(f.src, Neighbor())
        n.node_id = f.src
        n.role = f.payload[0]
        n.app_ver = f.payload[1]
        n.hops = max(0, self.cfg.ttl - f.ttl)
        n.last_seen_ms = self._now_ms
        n.hello_count += 1
        if len(self._neighbors) > MAX_NEIGHBORS:
            oldest = min(self._neighbors, key=lambda k: self._neighbors[k].last_seen_ms)
            del self._neighbors[oldest]

    def _seen_key(self, src: int, seq: int) -> bool:
        return (src, seq) in self._seen

    def _mark_seen(self, src: int, seq: int) -> None:
        key = (src, seq)
        self._seen_stamp += 1
        self._seen[key] = self._seen_stamp
        if len(self._seen) > DEDUP_CACHE_SIZE:
            oldest = min(self._seen, key=lambda k: self._seen[k])
            del self._seen[oldest]

    def _start_pending(self, dst: int, seq: int, raw: bytes) -> None:
        attempts = max(1, self.cfg.ack_attempts)
        self._pending.append({
            "dst": dst,
            "seq": seq,
            "retries_left": attempts - 1,
            "deadline_ms": self._now_ms + self.cfg.ack_timeout_ms,
            "frame": raw,
        })

    def _transmit(self, raw: bytes) -> bool:
        if self._transport.send_frame(raw):
            self.stats.tx_frames += 1
            return True
        self.stats.tx_errors += 1
        return False

    def _take_seq(self) -> int:
        s = self._seq
        self._seq = (self._seq + 1) & 0xFFFF
        if self._seq == SEQ_INVALID:
            self._seq = 0
        return s

    @staticmethod
    def _time_reached(now_ms: int, deadline_ms: int) -> bool:
        return ((now_ms - deadline_ms + 2**31) % 2**32) - 2**31 >= 0
