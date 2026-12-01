"""Безопасная работа с процессами и serial-портами (WSL2, usbipd).

Урок tools/radio.py: порт, оставшийся после отвала usbipd, при open() уводит
процесс в D-state (неубиваемый). Правила:
  - любой open() порта — только после probe_port() в изолированном процессе;
  - subprocess-обёртка НЕ ждёт вечно: по таймауту процесс бросается (kill
    отправляется, но не ожидается — D-state не умирает), родитель идёт дальше.

Зависимости: только pyserial (импортируется лениво, не нужен юнит-тестам).
"""

from __future__ import annotations

import subprocess
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path

FLEET_DIR = Path(__file__).resolve().parent
PROBE_SCRIPT = FLEET_DIR / "probe_port.py"


# ---------------------------------------------------------------- процессы


@dataclass
class RunResult:
    """Результат запуска подпроцесса."""
    cmd: list[str]
    returncode: int | None = None
    stdout: str = ""
    stderr: str = ""
    timed_out: bool = False
    error: str = ""       # ошибка запуска (нет бинаря и т.п.)

    @property
    def ok(self) -> bool:
        return self.returncode == 0 and not self.timed_out and not self.error

    @property
    def output(self) -> str:
        return self.stdout + self.stderr


def run(cmd: list[str], timeout: float = 30.0, input_bytes: bytes | None = None,
        cwd: str | None = None, env: dict | None = None) -> RunResult:
    """Запуск подпроцесса с жёстким таймаутом.

    В отличие от subprocess.run(), по истечении таймаута НЕ ожидаем завершения
    (процесс в D-state не умирает) — просто бросаем его и рапортуем timed_out.
    """
    result = RunResult(cmd=[str(c) for c in cmd])
    try:
        proc = subprocess.Popen(
            [str(c) for c in cmd],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            stdin=subprocess.PIPE if input_bytes is not None else subprocess.DEVNULL,
            cwd=cwd, env=env,
        )
    except OSError as e:
        result.error = f"{type(e).__name__}: {e}"
        result.returncode = -1
        return result

    out_chunks: list[bytes] = []
    err_chunks: list[bytes] = []

    def pump(stream, sink):
        try:
            while True:
                chunk = stream.read(4096)
                if not chunk:
                    break
                sink.append(chunk)
        except Exception:  # noqa: BLE001 — поток закрыт при kill
            pass

    threads = [
        threading.Thread(target=pump, args=(proc.stdout, out_chunks), daemon=True),
        threading.Thread(target=pump, args=(proc.stderr, err_chunks), daemon=True),
    ]
    for t in threads:
        t.start()
    if input_bytes is not None:
        try:
            proc.stdin.write(input_bytes)
            proc.stdin.close()
        except Exception:  # noqa: BLE001 — процесс мог умереть
            pass

    deadline = time.monotonic() + timeout
    while proc.poll() is None and time.monotonic() < deadline:
        time.sleep(0.02)

    if proc.poll() is None:
        result.timed_out = True
        result.returncode = None
        try:
            proc.kill()  # для обычных процессов убьётся; D-state просто бросаем
        except Exception:  # noqa: BLE001
            pass
    else:
        result.returncode = proc.returncode
    for t in threads:
        t.join(timeout=1.0)
    result.stdout = b"".join(out_chunks).decode(errors="replace")
    result.stderr = b"".join(err_chunks).decode(errors="replace")
    return result


# ---------------------------------------------------------------- порты


@dataclass
class PortInfo:
    """Serial-порт, обнаруженный в системе."""
    device: str
    vid: int | None = None
    pid: int | None = None
    description: str = ""
    hwid: str = ""


@dataclass
class PortProbe:
    """Итог безопасной проверки порта."""
    port: str
    alive: bool = False
    zombie: bool = False      # probe завис — порт «мёртвый», открытый процесс не убить
    detail: str = ""


def list_serial_ports() -> list[PortInfo]:
    """Список serial-портов (pyserial, лениво)."""
    try:
        from serial.tools import list_ports
    except ImportError:
        return []
    out = []
    for p in list_ports.comports():
        out.append(PortInfo(device=p.device, vid=p.vid, pid=p.pid,
                            description=p.description or "", hwid=p.hwid or ""))
    return out


def probe_port(port: str, timeout: float = 10.0) -> PortProbe:
    """Безопасная проверка: open/close в изолированном процессе с таймаутом.

    Если probe завис (таймаут) — это зомби-порт: НЕ открывать его в основном
    процессе, рекомендовать usbipd detach/attach или перетыкание USB.
    """
    result = run([sys.executable, str(PROBE_SCRIPT), port], timeout=timeout)
    if result.timed_out:
        return PortProbe(port, alive=False, zombie=True,
                         detail="probe завис (D-state): порт «зомби», переткните USB / usbipd detach+attach")
    if result.ok:
        return PortProbe(port, alive=True, detail="открывается")
    return PortProbe(port, alive=False, detail=(result.stderr or result.error or "ошибка открытия").strip())


def open_serial(port: str, baud: int = 57600, timeout: float = 0.2):
    """Открыть serial-порт (ПОСЛЕ probe_port()!).

    DTR/RTS не поднимаются до/при открытии — чтобы не дёргать автосброс ESP32.
    Возвращает объект serial.Serial.
    """
    try:
        import serial
    except ImportError:
        raise RuntimeError("Нужен pyserial: pip install pyserial") from None
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = timeout
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser
