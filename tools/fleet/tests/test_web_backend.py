"""Тесты бэкенда веб-интерфейса (web/backend.py): DemoBackend и RealBackend.

RealBackend тестируется на моках (железо отключено): мокаются вызовы ядра
(discover/flasher/provision/linktest/safeio) — сама обвязка работ/логов/форм
проверяется по-настоящему.
"""

import _ctx  # noqa: F401
import contextlib
import io
import os
import tempfile
import threading
import time
import unittest
from unittest import mock

import cli
import db_params
import linktest
import rawcmd
import safeio
from esptool_client import ChipInfo
from web import backend as be


def wait_job(job, timeout=5.0):
    """Дождаться завершения работы (демо с step_delay=0 завершается мгновенно)."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        snap = job.snapshot(0)
        if snap["status"] != "running":
            return snap
        time.sleep(0.01)
    raise AssertionError(f"работа {job.id} не завершилась за {timeout}с")


class FakeSer:
    """Фейковый serial-порт: готовые входные байты, запись в буфер."""

    def __init__(self, chunks=()):
        self._chunks = list(chunks)
        self.written = b""
        self.closed = False

    def read(self, n):
        if self._chunks:
            return self._chunks.pop(0)
        time.sleep(0.01)
        return b""

    def write(self, data):
        self.written += data

    def reset_input_buffer(self):
        pass

    def close(self):
        self.closed = True


# ================================================================ общее


class TestParamSpecsAndValidation(unittest.TestCase):
    def test_27_specs_in_three_groups(self):
        specs = be.param_specs()
        self.assertEqual(len(specs), 27)
        self.assertEqual(len({s["key"] for s in specs}), 27)
        groups = {s["group"] for s in specs}
        self.assertEqual(groups, {"Wi-Fi / ESP-NOW", "IP / сеть", "Serial / UART"})

    def test_enum_options_present(self):
        specs = {s["key"]: s for s in be.param_specs()}
        self.assertIn("options", specs["esp32_mode"])
        names = [o["name"] for o in specs["esp32_mode"]["options"]]
        self.assertIn("espnow_air", names)
        self.assertIn("options", specs["proto"])
        self.assertTrue(specs["wifi_pass"]["secret"])
        self.assertTrue(specs["espnow_secret"]["secret"])
        self.assertFalse(specs["baud"]["secret"])

    def test_validate_settings_parses_types(self):
        out = be.validate_settings({"esp32_mode": "espnow_gnd", "baud": "115200",
                                    "ssid": "net", "gpio_tx": "17"})
        self.assertEqual(out, {"esp32_mode": 5, "baud": 115200,
                               "ssid": "net", "gpio_tx": 17})

    def test_validate_settings_skips_empty(self):
        self.assertEqual(be.validate_settings({"espnow_secret": "", "baud": ""}), {})

    def test_validate_settings_rejects_bad_values(self):
        with self.assertRaises(be.BackendError):
            be.validate_settings({"baud": "fast"})
        with self.assertRaises(be.BackendError):
            be.validate_settings({"esp32_mode": "turbo"})
        with self.assertRaises(be.BackendError):
            be.validate_settings({"no_such_key": "1"})

    def test_build_settings_with_secret_file(self):
        secret = "A" * 43
        with tempfile.NamedTemporaryFile("w", suffix=".txt") as f:
            f.write(secret + "\n")
            f.flush()
            settings = be.build_settings({"baud": 115200}, secret_file=f.name)
        self.assertEqual(settings["espnow_secret"], secret)
        self.assertEqual(settings["baud"], 115200)
        self.assertEqual(settings["esp32_mode"], 4)  # fleet_defaults

    def test_build_settings_bad_secret_file(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt") as f:
            f.write("short\n")
            f.flush()
            with self.assertRaises(be.BackendError):
                be.build_settings({}, secret_file=f.name)


class TestJobRunner(unittest.TestCase):
    def test_success_and_streaming_log(self):
        runner = be.JobRunner()
        started = threading.Event()

        def work(job):
            job.emit("line-1")
            started.set()
            job.emit("line-2")
            return {"ok": True}

        job = runner.start("flash", "gnd", work)
        self.assertTrue(started.wait(2.0))
        snap = wait_job(job)
        self.assertEqual(snap["status"], "done")
        self.assertEqual(snap["result"], {"ok": True})
        self.assertEqual(snap["log"], ["line-1", "line-2"])
        self.assertEqual(snap["after"], 2)
        # инкрементальное чтение: after=1 вернёт только хвост
        self.assertEqual(runner.get(job.id).snapshot(1)["log"], ["line-2"])

    def test_error_marks_job_failed(self):
        runner = be.JobRunner()

        def work(job):
            raise RuntimeError("бум")

        snap = wait_job(runner.start("flash", "gnd", work))
        self.assertEqual(snap["status"], "error")
        self.assertIn("бум", snap["result"]["error"])
        self.assertIn("ошибка: бум", snap["log"])

    def test_unknown_job(self):
        with self.assertRaises(be.BackendError):
            be.JobRunner().get("j999")


# ================================================================ DemoBackend


class TestDemoBackend(unittest.TestCase):
    def setUp(self):
        self.backend = be.DemoBackend(step_delay=0.0)

    def test_list_nodes(self):
        nodes = self.backend.list_nodes()
        self.assertEqual([n["name"] for n in nodes], ["gnd", "air1", "air2"])
        gnd = nodes[0]
        self.assertEqual(gnd["chip"], "ESP32-S3")
        self.assertEqual(gnd["mac"], "aa:bb:cc:dd:ee:01")
        self.assertEqual(gnd["firmware"], "2.4.1 (build 23)")
        self.assertEqual(gnd["mode"], "espnow_gnd")
        self.assertEqual(gnd["proto"], "mavlink")
        self.assertTrue(gnd["online"])

    def test_status(self):
        st = self.backend.status()
        self.assertTrue(st["demo"])
        self.assertEqual(st["nodes_registered"], 3)

    def test_refresh_job_logs_all_nodes(self):
        snap = wait_job(self.backend.start_refresh())
        self.assertEqual(snap["result"]["nodes"], 3)
        log = "\n".join(snap["log"])
        for name in ("gnd", "air1", "air2"):
            self.assertIn(f"== {name} (", log)

    def test_node_detail_hides_secrets(self):
        node = self.backend.node_detail("gnd")
        self.assertEqual(node["settings"]["espnow_secret"], "")
        self.assertEqual(node["settings"]["wifi_pass"], "")
        self.assertEqual(node["secrets_hidden"],
                         ["wifi_pass", "espnow_secret"])
        self.assertEqual(node["settings"]["baud"], 57600)

    def test_node_detail_unknown(self):
        with self.assertRaises(be.BackendError):
            self.backend.node_detail("nope")

    def test_node_detail_by_port(self):
        self.assertEqual(self.backend.node_detail("/dev/ttyACM1")["name"], "air1")

    def test_flash_job(self):
        snap = wait_job(self.backend.start_flash("air1", {}))
        self.assertTrue(snap["result"]["ok"])
        log = "\n".join(snap["log"])
        self.assertIn("erase-flash: ok", log)
        self.assertIn("write-flash: ok", log)
        self.assertNotIn("verify", log)

    def test_flash_job_with_provision(self):
        snap = wait_job(self.backend.start_flash("air1", {"provision": True}))
        self.assertTrue(snap["result"]["provision"])
        self.assertIn("verify: ok", "\n".join(snap["log"]))

    def test_provision_job(self):
        settings = db_params.fleet_defaults(None) | {"baud": 115200}
        snap = wait_job(self.backend.start_provision("gnd", settings, {}))
        self.assertTrue(snap["result"]["ok"])
        self.assertTrue(snap["result"]["verified"])
        self.assertIn("baud            = 115200", "\n".join(snap["log"]))

    def test_link_test_job(self):
        snap = wait_job(self.backend.start_link_test(
            "gnd", "air1", {"frames": 20}))
        result = snap["result"]
        self.assertTrue(result["passed"])
        self.assertEqual(len(result["directions"]), 2)
        d0 = result["directions"][0]
        self.assertEqual(d0["direction"], "A->B")
        self.assertEqual(d0["sent"], 20)
        self.assertGreater(d0["avg_ms"], 0)
        self.assertIn("вердикт: PASS", "\n".join(snap["log"]))

    def test_link_test_bad_node(self):
        with self.assertRaises(be.BackendError):
            self.backend.start_link_test("gnd", "nope", {})

    def test_monitor_generates_parsed_traffic(self):
        self.backend.monitor_start("gnd")
        try:
            deadline = time.monotonic() + 3.0
            state = {}
            while time.monotonic() < deadline:
                state = self.backend.monitor_state()
                if state["bytes_total"] > 0:
                    break
                time.sleep(0.05)
            self.assertTrue(state["running"])
            self.assertGreater(state["bytes_total"], 0)
            self.assertIn("HEARTBEAT", state["mav_frames"])
            self.assertIn("LOCAL_POSITION_NED", state["mav_frames"])
            self.assertIn("LINK", state["crsf_frames"])
            self.assertIsNotNone(state["link_stats"])
            self.assertIn("LOCAL_POSITION_NED", state["telemetry"])
            self.assertIn("x", state["telemetry"]["LOCAL_POSITION_NED"])
        finally:
            self.backend.monitor_stop()
        self.assertFalse(self.backend.monitor_state()["running"])

    def test_monitor_start_twice_fails(self):
        self.backend.monitor_start("gnd")
        try:
            with self.assertRaises(be.BackendError):
                self.backend.monitor_start("air1")
        finally:
            self.backend.monitor_stop()

    def test_monitor_unknown_node(self):
        with self.assertRaises(be.BackendError):
            self.backend.monitor_start("nope")

    def test_run_command_discover(self):
        rc, out = self.backend.run_command(["discover", "gnd"])
        self.assertEqual(rc, 0)
        self.assertIn("== /dev/ttyACM0 ==", out)
        self.assertIn("ESP32-S3", out)
        self.assertIn("MAC: aa:bb:cc:dd:ee:01", out)

    def test_run_command_doctor(self):
        rc, out = self.backend.run_command(["doctor"])
        self.assertEqual(rc, 0)
        self.assertIn("usbipd", out)
        self.assertIn("/dev/ttyACM0", out)

    def test_run_command_cmd_raw(self):
        rc, out = self.backend.run_command(["cmd", "gnd", "raw", "fd0102", "--hex"])
        self.assertEqual(rc, 0)
        self.assertIn("отправлено 3 байт", out)
        self.assertIn("fd 09", out)  # hexdump ответа (HEARTBEAT)
        # ответ — валидный MAVLink-кадр (тот же код сборки, что у link-test)
        self.assertIn("получено 21 байт", out)

    def test_run_command_unknown(self):
        with self.assertRaises(be.BackendError):
            self.backend.run_command(["frobnicate"])
        with self.assertRaises(be.BackendError):
            self.backend.run_command([])


# ================================================================ RealBackend


class TestRealBackend(unittest.TestCase):
    def setUp(self):
        self.backend = be.RealBackend()

    def test_status_real(self):
        self.assertFalse(self.backend.status()["demo"])

    def test_run_command_allowlist(self):
        with self.assertRaises(be.BackendError):
            self.backend.run_command(["flash", "gnd"])
        with self.assertRaises(be.BackendError):
            self.backend.run_command([])

    def test_run_command_delegates_to_cli(self):
        with mock.patch("cli.main", return_value=0) as m:
            rc, out = self.backend.run_command(["discover", "--all"])
        self.assertEqual(rc, 0)
        m.assert_called_once_with(["discover", "--all"])

    def test_node_detail_redacts_secrets(self):
        info = mock.Mock()
        info.chip = ChipInfo(chip="esp32s3", chip_pretty="ESP32-S3",
                             chip_id="0x1", mac="aa:bb:cc:dd:ee:ff")
        info.settings = {"ssid": "net", "wifi_pass": "hunter22222",
                         "espnow_secret": "A" * 43, "baud": 57600}
        info.extra_keys = {}
        info.http_info = None
        info.errors = []
        with mock.patch("web.backend.discover_mod.discover_port",
                        return_value=info):
            node = self.backend.node_detail("/dev/ttyACM0")
        self.assertEqual(node["settings"]["wifi_pass"], "")
        self.assertEqual(node["settings"]["espnow_secret"], "")
        self.assertEqual(node["settings"]["ssid"], "net")
        self.assertEqual(node["chip"], "ESP32-S3")

    def test_flash_job_calls_flasher(self):
        def fake_flash(port, **kwargs):
            kwargs["on_log"]("чип: ESP32-S3")   # стрим в лог работы по мере появления
            kwargs["on_log"]("write-flash: ok")
            return mock.Mock(ok=True, log=["чип: ESP32-S3", "write-flash: ok"])

        with mock.patch("web.backend.flasher.flash_node",
                        side_effect=fake_flash) as m:
            job = self.backend.start_flash("/dev/ttyACM0", {"fw": "dronebridge"})
            snap = wait_job(job)
        self.assertTrue(snap["result"]["ok"])
        self.assertEqual(snap["log"], ["прошивка /dev/ttyACM0 (/dev/ttyACM0)",
                                       "чип: ESP32-S3", "write-flash: ok"])
        self.assertEqual(m.call_args.args[0], "/dev/ttyACM0")
        self.assertIsNotNone(m.call_args.kwargs["on_log"])

    def test_provision_job_calls_provision_nvs(self):
        result = mock.Mock(ok=True, verified=True, method="nvs",
                           log=["nvs-образ: 24576 байт"])
        settings = db_params.fleet_defaults(None)
        with mock.patch("web.backend.provision_mod.provision_nvs",
                        return_value=result) as m:
            snap = wait_job(self.backend.start_provision("/dev/ttyACM0",
                                                         settings, {}))
        self.assertTrue(snap["result"]["verified"])
        self.assertEqual(m.call_args.args[0], "/dev/ttyACM0")
        self.assertIsNotNone(m.call_args.kwargs["on_log"])

    def test_link_test_job_with_fake_ports(self):
        report = linktest.LinkReport(
            a2b=linktest.DirectionResult("A->B", sent=10, received=10,
                                         latencies_ms=[1.0, 2.0, 3.0]),
            b2a=linktest.DirectionResult("B->A", sent=10, received=0,
                                         latencies_ms=[]))
        pair = [FakeSer(), FakeSer()]
        with mock.patch("web.backend.safeio.open_checked",
                        side_effect=pair), \
             mock.patch("web.backend.linktest.run_link_test",
                        return_value=report):
            snap = wait_job(self.backend.start_link_test(
                "/dev/ttyACM0", "/dev/ttyACM1", {"frames": 10}))
        result = snap["result"]
        self.assertFalse(result["passed"])          # B->A: 0% доставки
        self.assertEqual(result["directions"][0]["avg_ms"], 2.0)
        self.assertIsNone(result["directions"][1]["avg_ms"])  # NaN -> None
        self.assertTrue(pair[0].closed and pair[1].closed)

    def test_link_test_requires_both(self):
        with self.assertRaises(be.BackendError):
            self.backend.start_link_test("", "air1", {})

    def test_monitor_feeds_from_serial(self):
        import struct
        import mavframes
        chunk = mavframes.build_frame_v2(
            0, struct.pack("<IBBBBB", 0, 1, 3, 0, 4, 3))
        ser = FakeSer([chunk, chunk])
        with mock.patch("web.backend.safeio.open_checked", return_value=ser):
            self.backend.monitor_start("/dev/ttyACM0")
            try:
                deadline = time.monotonic() + 3.0
                state = {}
                while time.monotonic() < deadline:
                    state = self.backend.monitor_state()
                    if state["bytes_total"] >= len(chunk) * 2:
                        break
                    time.sleep(0.02)
                self.assertEqual(state["mav_frames"], {"HEARTBEAT": 2})
            finally:
                self.backend.monitor_stop()
        self.assertTrue(ser.closed)

    def test_job_error_reported(self):
        with mock.patch("web.backend.flasher.flash_node",
                        side_effect=OSError("нет порта")):
            snap = wait_job(self.backend.start_flash("/dev/ttyACM0", {}))
        self.assertEqual(snap["status"], "error")
        self.assertIn("нет порта", snap["result"]["error"])


# ================================================================ CLI: web


class TestCliWebEntry(unittest.TestCase):
    """fleet web: парсер и авто-детект демо-режима (без запуска сервера)."""

    PULT = safeio.PortInfo(device="/dev/ttyACM0", vid=0x0483, pid=0x5740)   # RadioMaster
    ESP = safeio.PortInfo(device="/dev/ttyACM1", vid=0x1A86, pid=0x55D4)    # CH343 (ESP32-S3)

    def _args(self, *extra):
        return cli.build_parser().parse_args(
            ["--nodes-file", "/no/such/nodes.csv", "web", *extra])

    def _cmd_web(self, args, ports):
        with mock.patch("cli.list_serial_ports", return_value=ports), \
             mock.patch("web.server.run_server", return_value=0) as run, \
             contextlib.redirect_stdout(io.StringIO()):
            rc = cli.cmd_web(args)
        return rc, run.call_args.args[2]  # (rc, backend)

    def test_parser_web_flags(self):
        args = self._args("--demo", "--port", "9090", "--host", "0.0.0.0")
        self.assertIs(args.func, cli.cmd_web)
        self.assertTrue(args.demo)
        self.assertEqual(args.port, 9090)
        self.assertEqual(args.host, "0.0.0.0")

    def test_auto_demo_without_ports(self):
        rc, backend = self._cmd_web(self._args(), [])
        self.assertEqual(rc, 0)
        self.assertTrue(backend.demo)

    def test_pult_is_not_fleet_hardware(self):
        # пульт RadioMaster (STMicro) — не узел ESP-сети: остаётся демо
        rc, backend = self._cmd_web(self._args(), [self.PULT])
        self.assertTrue(backend.demo)

    def test_esp_port_switches_to_real(self):
        rc, backend = self._cmd_web(self._args(), [self.ESP])
        self.assertFalse(backend.demo)
        self.assertIsInstance(backend, be.RealBackend)

    def test_explicit_demo_wins(self):
        rc, backend = self._cmd_web(self._args("--demo"), [self.ESP])
        self.assertTrue(backend.demo)

    def test_real_flag_wins(self):
        rc, backend = self._cmd_web(self._args("--real"), [])
        self.assertFalse(backend.demo)

    def test_registry_counts_as_hardware(self):
        with tempfile.NamedTemporaryFile("w", suffix=".csv", delete=False) as f:
            f.write("name,port,busid\ngnd,/dev/ttyACM9,1-7\n")
            path = f.name
        try:
            args = cli.build_parser().parse_args(["--nodes-file", path, "web"])
            rc, backend = self._cmd_web(args, [])
        finally:
            os.unlink(path)
        self.assertFalse(backend.demo)


if __name__ == "__main__":
    unittest.main()
