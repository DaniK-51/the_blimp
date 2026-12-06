"""Интеграционные тесты HTTP API и статики веб-интерфейса (web/server.py).

Поднимается настоящий ThreadingHTTPServer на свободном порте с FakeBackend
(железо отключено) — запросы идут по HTTP через urllib.
"""

import _ctx  # noqa: F401
import json
import threading
import time
import unittest
import urllib.error
import urllib.request

from web import backend as be
from web import server as web_server


def request(url, data=None):
    """HTTP-запрос -> (код, JSON-объект или None, сырые байты)."""
    body = json.dumps(data).encode() if data is not None else None
    req = urllib.request.Request(url, data=body, method="POST" if body else "GET")
    if body:
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            raw = resp.read()
            code = resp.status
            ctype = resp.headers.get("Content-Type", "")
    except urllib.error.HTTPError as e:
        raw = e.read()
        code = e.code
        ctype = e.headers.get("Content-Type", "")
    data_out = json.loads(raw) if "json" in ctype else None
    return code, data_out, raw


def wait_job(base, job_id, timeout=10.0):
    """Собрать лог работы построчно (как браузер: ?after=N), дождаться конца."""
    after = 0
    lines = []
    result = None
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        code, snap, _ = request(f"{base}/api/jobs/{job_id}?after={after}")
        assert code == 200, snap
        lines += snap["log"]
        after = snap["after"]
        if snap["status"] != "running":
            result = snap["result"]
            return snap["status"], lines, result
        time.sleep(0.02)
    raise AssertionError(f"работа {job_id} не завершилась")


class TestWebServer(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.backend = be.FakeBackend(step_delay=0.0)
        cls.server = web_server.make_server("127.0.0.1", 0, cls.backend)
        cls.base = f"http://127.0.0.1:{cls.server.server_address[1]}"
        cls.thread = threading.Thread(target=cls.server.serve_forever,
                                      daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()

    # ------------------------------------------------ статика

    def test_index_page_served(self):
        code, data, raw = request(self.base + "/")
        self.assertEqual(code, 200)
        self.assertIsNone(data)  # не JSON
        page = raw.decode()
        self.assertIn("<title>fleet", page)
        for marker in ("Дашборд", "Монитор", "Link test", "Консоль",
                       "settings-form", "provision"):
            self.assertIn(marker, page)

    def test_static_index_alias(self):
        code, _data, raw = request(self.base + "/static/index.html")
        self.assertEqual(code, 200)
        self.assertIn(b"<!doctype html>", raw)

    def test_static_missing_file_404(self):
        code, data, _ = request(self.base + "/static/nope.js")
        self.assertEqual(code, 404)
        self.assertFalse(data["ok"])

    def test_unknown_route_404(self):
        code, data, _ = request(self.base + "/api/nope")
        self.assertEqual(code, 404)
        self.assertIn("нет маршрута", data["error"])

    # ------------------------------------------------ узлы

    def test_status(self):
        code, data, _ = request(self.base + "/api/status")
        self.assertEqual(code, 200)
        self.assertTrue(data["ok"])
        self.assertNotIn("demo", data)
        self.assertEqual(data["nodes_registered"], 3)

    def test_nodes_list(self):
        code, data, _ = request(self.base + "/api/nodes")
        self.assertEqual(code, 200)
        names = [n["name"] for n in data["nodes"]]
        self.assertEqual(names, ["gnd", "air1", "air2"])
        self.assertEqual(data["nodes"][0]["chip"], "ESP32-S3")

    def test_nodecmd(self):
        code, data, _ = request(self.base + "/api/nodecmd",
                                {"target": "gnd", "command": "info"})
        self.assertEqual(code, 200)
        self.assertTrue(data["ok"])
        self.assertTrue(data["lines"])

    def test_nodecmd_unknown_node_400(self):
        code, data, _ = request(self.base + "/api/nodecmd",
                                {"target": "нет_такого", "command": "info"})
        self.assertEqual(code, 400)
        self.assertFalse(data["ok"])

    def test_nodes_refresh_job(self):
        code, data, _ = request(self.base + "/api/nodes/refresh", {})
        self.assertEqual(code, 200)
        status, lines, result = wait_job(self.base, data["job"])
        self.assertEqual(status, "done")
        self.assertEqual(result["nodes"], 3)
        self.assertTrue(any("gnd" in ln for ln in lines))

    def test_node_detail(self):
        code, data, _ = request(self.base + "/api/node?target=gnd")
        self.assertEqual(code, 200)
        node = data["node"]
        self.assertEqual(node["name"], "gnd")
        self.assertEqual(node["settings"]["espnow_secret"], "")  # скрыт
        self.assertEqual(node["settings"]["baud"], 57600)

    def test_node_detail_unknown_400(self):
        code, data, _ = request(self.base + "/api/node?target=nope")
        self.assertEqual(code, 400)
        self.assertFalse(data["ok"])

    def test_params(self):
        code, data, _ = request(self.base + "/api/params")
        self.assertEqual(code, 200)
        self.assertEqual(len(data["params"]), 27)
        keys = [p["key"] for p in data["params"]]
        for key in ("esp32_mode", "baud", "espnow_secret", "gpio_tx"):
            self.assertIn(key, keys)

    # ------------------------------------------------ работы

    def test_flash_job_streams_log(self):
        code, data, _ = request(self.base + "/api/jobs",
                                {"kind": "flash", "target": "air2",
                                 "provision": True})
        self.assertEqual(code, 200)
        status, lines, result = wait_job(self.base, data["job"])
        self.assertEqual(status, "done")
        self.assertTrue(result["ok"])
        self.assertTrue(result["provision"])
        self.assertIn("erase-flash: ok", lines)
        self.assertIn("write-flash: ok", lines)
        self.assertIn("verify: ok", " ".join(lines))

    def test_job_log_incremental_after(self):
        # лог читается инкрементально: ?after=N отдаёт только хвост
        cls_backend = be.FakeBackend(step_delay=0.02)
        srv = web_server.make_server("127.0.0.1", 0, cls_backend)
        base = f"http://127.0.0.1:{srv.server_address[1]}"
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        try:
            code, data, _ = request(base + "/api/jobs",
                                    {"kind": "provision", "target": "gnd",
                                     "settings": {}})
            job_id = data["job"]
            seen = []
            after = 0
            snapshots = []
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                _c, snap, _ = request(f"{base}/api/jobs/{job_id}?after={after}")
                seen += snap["log"]
                snapshots.append(len(snap["log"]))
                after = snap["after"]
                if snap["status"] != "running":
                    break
                time.sleep(0.01)
            self.assertGreater(after, 5)          # строк накопилось
            self.assertEqual(len(seen), after)    # без потерь и дублей
            self.assertGreater(len(snapshots), 1)  # было несколько доз
        finally:
            srv.shutdown()
            srv.server_close()

    def test_provision_job_with_overrides(self):
        code, data, _ = request(self.base + "/api/jobs",
                                {"kind": "provision", "target": "air1",
                                 "settings": {"esp32_mode": "espnow_gnd",
                                              "baud": "115200"}})
        self.assertEqual(code, 200)
        status, lines, result = wait_job(self.base, data["job"])
        self.assertEqual(status, "done")
        self.assertTrue(result["verified"])
        joined = "\n".join(lines)
        self.assertIn("esp32_mode      = 5", joined)
        self.assertIn("baud            = 115200", joined)

    def test_provision_bad_value_400(self):
        code, data, _ = request(self.base + "/api/jobs",
                                {"kind": "provision", "target": "air1",
                                 "settings": {"baud": "fast"}})
        self.assertEqual(code, 400)
        self.assertIn("baud", data["error"])

    def test_unknown_job_kind_400(self):
        code, data, _ = request(self.base + "/api/jobs", {"kind": "nuke"})
        self.assertEqual(code, 400)
        self.assertIn("nuke", data["error"])

    def test_unknown_job_404_400(self):
        code, data, _ = request(self.base + "/api/jobs/j99999")
        self.assertEqual(code, 400)  # BackendError -> 400
        self.assertIn("j99999", data["error"])

    def test_link_test_job(self):
        code, data, _ = request(self.base + "/api/jobs",
                                {"kind": "link-test", "a": "gnd", "b": "air1",
                                 "frames": 15})
        self.assertEqual(code, 200)
        status, lines, result = wait_job(self.base, data["job"])
        self.assertEqual(status, "done")
        self.assertTrue(result["passed"])
        self.assertEqual(len(result["directions"]), 2)
        self.assertIn("PASS", " ".join(lines))

    def test_link_test_missing_node_400(self):
        code, data, _ = request(self.base + "/api/jobs",
                                {"kind": "link-test", "a": "gnd"})
        self.assertEqual(code, 400)

    # ------------------------------------------------ монитор

    def test_monitor_flow(self):
        code, data, _ = request(self.base + "/api/monitor/start",
                                {"target": "gnd"})
        self.assertEqual(code, 200, data)
        try:
            state = {}
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                _c, state, _ = request(self.base + "/api/monitor/state")
                if state["bytes_total"] > 0:
                    break
                time.sleep(0.05)
            self.assertTrue(state["running"])
            self.assertGreater(state["bytes_total"], 0)
            self.assertIn("HEARTBEAT", state["mav_frames"])
            self.assertIn("LINK", state["crsf_frames"])
            self.assertIn("HEARTBEAT", state["telemetry"])
        finally:
            code, data, _ = request(self.base + "/api/monitor/stop", {})
            self.assertEqual(code, 200)
        _c, state, _ = request(self.base + "/api/monitor/state")
        self.assertFalse(state["running"])

    def test_monitor_bad_node_400(self):
        code, data, _ = request(self.base + "/api/monitor/start",
                                {"target": "nope"})
        self.assertEqual(code, 400)
        self.assertFalse(data["ok"])

    # ------------------------------------------------ консоль

    def test_console_discover(self):
        code, data, _ = request(self.base + "/api/console/run",
                                {"argv": "discover gnd"})
        self.assertEqual(code, 200)
        self.assertEqual(data["rc"], 0)
        self.assertIn("MAC: aa:bb:cc:dd:ee:01", data["output"])

    def test_console_cmd_raw(self):
        code, data, _ = request(self.base + "/api/console/run",
                                {"argv": "cmd gnd raw fd0102 --hex"})
        self.assertEqual(code, 200)
        self.assertIn("отправлено 3 байт", data["output"])

    def test_console_not_allowed_400(self):
        code, data, _ = request(self.base + "/api/console/run",
                                {"argv": "flash gnd"})
        self.assertEqual(code, 400)

    def test_console_empty_400(self):
        code, data, _ = request(self.base + "/api/console/run", {"argv": ""})
        self.assertEqual(code, 400)

    # ------------------------------------------------ ошибки протокола

    def test_bad_json_body_400(self):
        req = urllib.request.Request(self.base + "/api/jobs",
                                     data=b"{not json", method="POST")
        req.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(req, timeout=10) as resp:
                code, raw = resp.status, resp.read()
        except urllib.error.HTTPError as e:
            code, raw = e.code, e.read()
        self.assertEqual(code, 400)
        self.assertFalse(json.loads(raw)["ok"])


if __name__ == "__main__":
    unittest.main()
