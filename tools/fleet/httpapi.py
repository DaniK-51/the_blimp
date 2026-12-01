"""HTTP API веб-морды DroneBridge for ESP32 v2.4.1 (клиент).

Endpoints (main/http_server.c, тег v2.4.1):
  GET  /api/system/info     — версия прошивки, модель чипа, MAC;
  GET  /api/system/clients  — подключённые Wi-Fi/UDP клиенты;
  GET  /api/system/stats    — статистика;
  GET  /api/settings        — все настройки JSON (ключ = имя NVS);
  POST /api/settings        — применить настройки (JSON), сохранить и перезагрузить
                              (ответ {"status": "success", "msg": "Settings changed! Rebooting ..."});
  POST /api/settings/espnow-secret/rotate — сгенерировать новый секрет ESP-NOW;
  POST /api/settings/clients/udp, GET /api/settings/clients/clear_udp.

Авторизации нет (как в прошивке). Работает, когда узел в Wi-Fi-режиме.
"""

from __future__ import annotations

import json
import urllib.error
import urllib.request

DEFAULT_TIMEOUT = 5.0


class HttpApiError(Exception):
    """Узел недоступен / неожиданный ответ."""


def _request(url: str, data: bytes | None = None, timeout: float = DEFAULT_TIMEOUT,
             method: str = "GET") -> dict:
    req = urllib.request.Request(url, data=data, method=method)
    if data is not None:
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            body = resp.read()
    except (urllib.error.URLError, OSError, ValueError) as e:
        raise HttpApiError(f"{url}: {e}") from e
    try:
        return json.loads(body)
    except json.JSONDecodeError as e:
        raise HttpApiError(f"{url}: не JSON в ответе: {body[:100]!r}") from e


def get_system_info(host: str, timeout: float = DEFAULT_TIMEOUT) -> dict:
    return _request(f"http://{host}/api/system/info", timeout=timeout)


def get_settings(host: str, timeout: float = DEFAULT_TIMEOUT) -> dict:
    return _request(f"http://{host}/api/settings", timeout=timeout)


def post_settings(host: str, settings: dict, timeout: float = DEFAULT_TIMEOUT) -> dict:
    """Применить настройки (узел сохранит их в NVS и перезагрузится)."""
    body = json.dumps(settings).encode()
    return _request(f"http://{host}/api/settings", data=body, timeout=timeout,
                    method="POST")
