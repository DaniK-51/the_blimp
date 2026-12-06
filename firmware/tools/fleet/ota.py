"""fleet ota — прошивка узла blimpnet по воздуху через шлюз-соседа.

Путь образа: PC --(UART, мост `bridge`)--> шлюз --(ESP-NOW, flood)--> узел.

PC работает как узел 0x0000 («база», адресация docs/p2p-network.md) на
зеркале протокола tools/blimpnet: кадры FILE_START/FILE_CHUNK/FILE_END с
need_ack и ретрансмиссиями, ответ — FILE_END-статусом. Приёмник (esp/main/
ota.cpp) проверяет crc32 и переключает OTA-слот; битый образ не стартует.

Скорость ограничена консолью шлюза (115200): образ ~770 КБ — около минуты.
"""

from __future__ import annotations

import struct
import sys
import time
import zlib
from pathlib import Path

# Зеркало протокола (tools/blimpnet) и ядро инструментов (tools/fleet).
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import blimpnet.codec as codec  # noqa: E402
import blimpnet.transports as transports  # noqa: E402

import nodeconsole  # noqa: E402
import safeio  # noqa: E402

CONSOLE_BAUD = nodeconsole.CONSOLE_BAUD
PC_NODE_ID = 0x0000   # «база» — наш node id в сети
TTL = 8
CHUNK_DATA = 235      # данных в чанке (payload кадра <= 240 Б)
ACK_TIMEOUT = 0.6     # ожидание ACK на кадр, с
ACK_RETRIES = 4       # всего передач кадра (как в ядре: 3x500 мс + запас)
STATUS_TIMEOUT = 5.0  # ожидание FILE_END-статуса после последнего чанка


class OtaError(RuntimeError):
    """Ошибка прошивки (шлюз/связь/отказ приёмника)."""


class OtaSender:
    """Клиентская сторона переноса: надёжная отправка FILE_* одному узлу.

    Оконная передача (окно kWindow): следующие чанки уходят, не дожидаясь
    ACK предыдущего; подтверждения собираются пакетно. На стенде
    поочерёдная схема «отправь-жди» теряла ACK на ~9-м обмене, а слитая
    (burst) — надёжна; окно совмещает надёжность burst со скоростью.
    Неподтверждённые кадры повторяются ТЕМ ЖЕ кадром (дедуп ядра
    пере-ACK'ает дубликаты).
    """

    kWindow = 4

    def __init__(self, transport, target: int, log=print):
        self.t = transport
        self.target = target
        self.log = log
        self.seq = 0
        self.status_frame: codec.Frame | None = None  # пойманный FILE_END-статус
        self.acked: set[int] = set()  # подтверждённые seq

    def _next_seq(self) -> int:
        self.seq = (self.seq + 1) & 0xFFFF
        return self.seq

    def _drain(self) -> None:
        """Собрать входящее: ACK -> acked, FILE_END-статус/прогресс -> последний."""
        for r in self.t.poll():
            if (r.type == codec.MsgType.ACK and r.src == self.target
                    and r.seq not in self.acked):
                self.acked.add(r.seq)
            elif (r.type == codec.MsgType.FILE_END and r.src == self.target
                    and r.len >= 5):
                self.status_frame = r  # всегда самый свежий

    def _send_reliable(self, msg_type: int, payload: bytes) -> bool:
        """Отправить кадр и дождаться его ACK (окно: пока ждём — крутим drain)."""
        seq = self._next_seq()
        f = codec.Frame(src=PC_NODE_ID, dst=self.target, ttl=TTL,
                        type=int(msg_type), seq=seq, payload=payload)
        f.need_ack = True
        raw = codec.encode_frame(f)
        for attempt in range(ACK_RETRIES):
            self.t.send_frame(raw)
            deadline = time.time() + ACK_TIMEOUT
            while time.time() < deadline:
                self._drain()
                if seq in self.acked:
                    return True
                time.sleep(0.005)
            self.log(f"  повтор {attempt + 1}/{ACK_RETRIES} (нет ACK)")
        return False

    def file_start(self, size: int, crc32: int) -> None:
        payload = struct.pack("<BII", 0, size, crc32)
        if not self._send_reliable(codec.MsgType.FILE_START, payload):
            raise OtaError("FILE_START: нет ACK от узла")
        self.log(f"OTA: старт, {size} Б, crc32={crc32:08x}")

    def file_chunk(self, offset: int, data: bytes) -> None:
        payload = struct.pack("<I", offset) + data
        if not self._send_reliable(codec.MsgType.FILE_CHUNK, payload):
            raise OtaError(f"чанк {offset}: нет ACK от узла")
        # фейл-фаст: приёмник уже отверг образ — не гоняем оставшиеся чанки
        if self.status_frame is not None:
            status, written = struct.unpack("<BI", self.status_frame.payload[:5])
            raise OtaError(
                f"приёмник отверг данные: статус {status}, записано {written} Б")

    def _chunk_frame(self, offset: int, data: bytes) -> tuple[int, bytes]:
        """Кадр чанка (отправка — на стороне окна)."""
        seq = self._next_seq()
        f = codec.Frame(src=PC_NODE_ID, dst=self.target, ttl=TTL,
                        type=int(codec.MsgType.FILE_CHUNK), seq=seq,
                        payload=struct.pack("<I", offset) + data)
        f.need_ack = True
        return seq, codec.encode_frame(f)

    def transfer(self, image: bytes) -> None:
        """Оконная передача чанков: окно kWindow, продвижение — по ПРИКЛАДНОМУ
        прогрессу приёмника (FILE_END-статус [0][written] после каждого чанка).

        Не по ACK ядра: на стенде потеря служебных ACK при живых данных рвала
        передачу (данные доходят надёжно, ACK — нет). Неподтверждённые
        повторяются ТЕМ ЖЕ кадром (дедуп ядра пере-ACK'ает дубликаты).
        """
        offset = 0
        inflight: dict[int, tuple[int, float, bytes]] = {}  # seq -> (offset, sent_at, raw)
        confirmed = 0               # подтверждено прогрессом, Б
        next_report = 10
        while offset < len(image) or inflight:
            # дозаполнить окно от подтверждённой границы
            while offset < len(image) and len(inflight) < self.kWindow:
                chunk = image[offset:offset + CHUNK_DATA]
                seq, raw = self._chunk_frame(offset, chunk)
                self.t.send_frame(raw)
                inflight[seq] = (offset, time.time(), raw)
                offset += len(chunk)
            # прогресс от приёмника: written растёт по мере записи чанков
            self._drain()
            if self.status_frame is not None:
                status, written = struct.unpack("<BI", self.status_frame.payload[:5])
                self.status_frame = None
                if status != 0:
                    raise OtaError(
                        f"приёмник отверг данные: статус {status}, записано {written} Б")
                if written > confirmed:
                    confirmed = written
            done = [s for s, (off, _, _) in inflight.items()
                    if off < confirmed]
            for s in done:
                del inflight[s]
            # повтор всего окна (go-back-n) по таймауту прогресса
            now = time.time()
            for s, (off, sent_at, raw) in list(inflight.items()):
                if now - sent_at > ACK_TIMEOUT:
                    self.t.send_frame(raw)
                    inflight[s] = (off, now, raw)
                    self.log(f"  повтор окна от {off} (нет прогресса)")
                    break
            if offset >= len(image) and not inflight:
                break
            time.sleep(0.01)
            percent = min(100, confirmed * 100 // max(len(image), 1))
            if percent >= next_report:
                next_report += 10
                self.log(f"OTA: {confirmed}/{len(image)} ({percent}%)")

    def file_end(self) -> tuple[int, int]:
        """END -> (статус, записано Б). Статус 0 — успех."""
        if not self._send_reliable(codec.MsgType.FILE_END, b""):
            raise OtaError("FILE_END: нет ACK от узла")
        deadline = time.time() + STATUS_TIMEOUT
        while time.time() < deadline and self.status_frame is None:
            self.t.poll()
            time.sleep(0.02)
        if self.status_frame is None:
            raise OtaError("нет FILE_END-статуса от узла")
        status, written = struct.unpack("<BI", self.status_frame.payload[:5])
        return status, written


def ota_update(gateway_port: str, target: int, image: bytes,
               log=print) -> None:
    """Прошить узел target образом image через шлюз на gateway_port.

    Бросает OtaError при любой ошибке; успех — молча (лог пишет прогресс).
    """
    if not image:
        raise OtaError("пустой образ")
    crc = zlib.crc32(image) & 0xFFFFFFFF

    ser = safeio.open_checked(gateway_port, baud=CONSOLE_BAUD)
    try:
        ser.write(b"bridge\n")
        ser.flush()
        ser.flush()
        buf = b""
        deadline = time.time() + 5.0
        while time.time() < deadline and b"bridge: ok" not in buf:
            buf += ser.read(256) or b""
        if b"bridge: ok" not in buf:
            raise OtaError("шлюз не включил мост (bridge: ok не получен)")
        time.sleep(0.2)
        ser.reset_input_buffer()  # хвост текстового режима/HELLO до сырого

        transport = transports.SerialTransport(ser)
        sender = OtaSender(transport, target, log=log)

        sender.file_start(len(image), crc)
        time.sleep(1.5)  # цель стирает OTA-слот — WiFi/приём в это окно глухие
        sender.transfer(image)

        status, written = sender.file_end()
        if status != 0:
            raise OtaError(f"приёмник отверг образ: статус {status}, "
                           f"записано {written}/{len(image)} Б")
        log(f"OTA: образ принят ({written} Б); узел перезагрузится")
    except OtaError:
        raise
    finally:
        try:
            # маркер выхода из моста (мост шлюза парсер его бросит, в эфир
            # не уйдёт); иначе self-heal 60 с — следующий запуск подождёт
            ser.write(b"exit\n")
            ser.flush()
        except Exception:  # noqa: BLE001
            pass
        ser.close()
