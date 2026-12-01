"""Тесты реестра узлов (nodes) и сырого вывода (rawcmd)."""

import _ctx  # noqa: F401
import tempfile
import unittest
from pathlib import Path

import nodes
import rawcmd


class TestRegistry(unittest.TestCase):
    def test_missing_file_is_empty(self):
        with tempfile.TemporaryDirectory() as td:
            self.assertEqual(nodes.load_registry(Path(td) / "nope.csv"), {})

    def test_load_and_resolve(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "nodes.csv"
            p.write_text("name,port,busid\n"
                         "gnd,/dev/ttyACM0,1-7\n"
                         "air1,/dev/ttyACM1,\n"
                         "# комментарий,x,y\n")
            reg = nodes.load_registry(p)
            self.assertEqual(set(reg), {"gnd", "air1"})
            self.assertEqual(reg["gnd"].busid, "1-7")
            self.assertEqual(nodes.resolve_node("gnd", reg), "/dev/ttyACM0")
            # путь порта проходит напрямую, даже если его нет в реестре
            self.assertEqual(nodes.resolve_node("/dev/ttyUSB5", reg), "/dev/ttyUSB5")

    def test_unknown_node(self):
        with self.assertRaises(nodes.NodeError):
            nodes.resolve_node("nope", {})

    def test_bad_registry_line(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "nodes.csv"
            p.write_text("name,port\nonlyname\n")
            with self.assertRaises(nodes.NodeError):
                nodes.load_registry(p)


class TestRawCmd(unittest.TestCase):
    def test_parse_hex(self):
        self.assertEqual(rawcmd.parse_data("fd 01 02", as_hex=True), b"\xfd\x01\x02")
        self.assertEqual(rawcmd.parse_data("fd0102", as_hex=True), b"\xfd\x01\x02")
        with self.assertRaises(rawcmd.CmdError):
            rawcmd.parse_data("zz", as_hex=True)

    def test_parse_text(self):
        self.assertEqual(rawcmd.parse_data("hello"), b"hello")

    def test_hexdump(self):
        out = rawcmd.hexdump(b"\x00\x41\x42")
        self.assertIn("00 41 42", out)
        self.assertIn("|.AB|", out)

    def test_run_raw(self):
        class FakeSer:
            def __init__(self):
                self.written = b""
                self.n = 0

            def write(self, data):
                self.written += data

            def read(self, n):
                self.n += 1
                return b"pong" if self.n == 1 else b""

        ser = FakeSer()
        got = rawcmd.run_raw(ser, b"ping", wait_s=0.05)
        self.assertEqual(ser.written, b"ping")
        self.assertEqual(got, b"pong")


if __name__ == "__main__":
    unittest.main()
