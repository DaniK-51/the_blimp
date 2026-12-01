"""fleet — единый инструмент управления сетью ESP-точек (DroneBridge for ESP32).

Подкоманды:
  doctor     состояние usbipd/портов + рекомендации
  discover   опрос узлов: чип/MAC, настройки NVS, HTTP-инфо
  flash      полная прошивка узла (erase + write по адресам релиза)
  provision  применить настройки без веб-морды (NVS-образ / HTTP)
  monitor    снять трафик узла: MAVLink + CRSF статистика, LQ
  link-test  тест эфира между двумя узлами (кадры туда-сюда, задержки)
  cmd        сырой вывод в узел (hex или текст) для отладки

Запуск: python3 tools/fleet <подкоманда> [--help]
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import db_params
import doctor as doctor_mod
import discover as discover_mod
import flasher
import linktest
import monitor as monitor_mod
import nodes as nodes_mod
import provision as provision_mod
import rawcmd
from esptool_client import Esptool, EsptoolError
from safeio import list_serial_ports, open_serial, probe_port

DEFAULT_BAUD = 57600  # baud прошивки DroneBridge по умолчанию (и наш)


def _fail(msg: str) -> int:
    print(f"ошибка: {msg}", file=sys.stderr)
    return 1


# ---------------------------------------------------------------- общее


def _make_esptool(args) -> Esptool:
    return Esptool(binary=args.esptool)


def _collect_ports(args) -> list[tuple[str, str]]:
    """(имя, порт) для --all: реестр узлов либо все найденные serial-порты."""
    registry = nodes_mod.load_registry(args.nodes_file)
    if registry:
        return [(n.name, n.port) for n in registry.values()]
    return [(p.device, p.device) for p in list_serial_ports()
            if p.device.startswith(("/dev/ttyACM", "/dev/ttyUSB"))]


def _resolve_targets(args) -> list[tuple[str, str]]:
    """Узлы из аргументов: --all либо список имён/портов."""
    registry = nodes_mod.load_registry(args.nodes_file)
    if getattr(args, "all", False):
        targets = _collect_ports(args)
        if not targets:
            raise nodes_mod.NodeError("--all: нет ни узлов в реестре, ни serial-портов")
        return targets
    names = getattr(args, "nodes", None) or ([args.node] if getattr(args, "node", None) else [])
    if not names:
        raise nodes_mod.NodeError("укажите узел (имя/порт) или --all")
    return [(name, nodes_mod.resolve_node(name, registry)) for name in names]


def _open_checked(port: str, baud: int):
    """Открыть порт ТОЛЬКО после безопасной проверки (защита от зомби)."""
    probe = probe_port(port, timeout=10.0)
    if probe.zombie:
        raise RuntimeError(f"{port}: {probe.detail}")
    if not probe.alive:
        raise RuntimeError(f"{port}: порт не открывается ({probe.detail})")
    return open_serial(port, baud=baud)


# ---------------------------------------------------------------- doctor


def cmd_doctor(args) -> int:
    report = doctor_mod.collect(probe=not args.no_probe,
                                probe_timeout=args.probe_timeout)
    print(doctor_mod.format_report(report))
    return 0


# ---------------------------------------------------------------- discover


def cmd_discover(args) -> int:
    try:
        targets = _resolve_targets(args)
    except nodes_mod.NodeError as e:
        return _fail(str(e))
    esptool = _make_esptool(args)
    for name, port in targets:
        info = discover_mod.discover_port(port, esptool=esptool,
                                          use_http=bool(args.http),
                                          http_host=args.http if args.http not in (None, True) else None)
        print(discover_mod.format_node(info))
        print()
    return 0


# ---------------------------------------------------------------- flash


def cmd_flash(args) -> int:
    try:
        targets = _resolve_targets(args)
    except nodes_mod.NodeError as e:
        return _fail(str(e))
    esptool = _make_esptool(args)
    failed = 0
    for name, port in targets:
        print(f"== прошивка {name} ({port}) ==")
        try:
            result = flasher.flash_node(port, fw=args.fw, variant=args.variant,
                                        esptool=esptool,
                                        release_root=Path(args.release_root) if args.release_root else None,
                                        erase=not args.no_erase)
        except (EsptoolError, OSError) as e:
            print(f"  ошибка: {e}")
            failed += 1
            continue
        for line in result.log:
            print("  " + line)
        if not result.ok:
            failed += 1
            continue
        if args.provision:
            # одна команда: после прошивки применить настройки по умолчанию
            try:
                secret = db_params.load_secret()
            except (OSError, db_params.ParamError) as e:
                print(f"  ошибка секрета: {e}")
                failed += 1
                continue
            settings = db_params.fleet_defaults(secret)
            prov = provision_mod.provision_nvs(port, settings, esptool=esptool)
            for line in prov.log:
                print("  " + line)
            print(f"  provision: {'ok' if prov.ok else 'FAIL'}")
            if not prov.ok:
                failed += 1
        print()
    return 1 if failed else 0


# ---------------------------------------------------------------- provision


def _build_settings(args) -> dict:
    """Настройки: defaults (+секрет) <- --params csv <- key=value."""
    secret = None
    if not args.no_secret:
        try:
            secret = db_params.load_secret(args.secret_file)
        except FileNotFoundError:
            return _fail_exit(f"нет файла секрета: {args.secret_file or db_params.DEFAULT_SECRET_FILE}")
        except db_params.ParamError as e:
            return _fail_exit(str(e))
    settings = db_params.fleet_defaults(secret)
    if args.params:
        try:
            settings.update(db_params.load_params_csv(args.params))
        except (db_params.ParamError, OSError) as e:
            return _fail_exit(str(e))
    if args.kv:
        try:
            settings.update(db_params.parse_kv(args.kv))
        except db_params.ParamError as e:
            return _fail_exit(str(e))
    return settings


def _fail_exit(msg: str):
    raise ValueError(msg)


def cmd_provision(args) -> int:
    try:
        targets = _resolve_targets(args)
    except nodes_mod.NodeError as e:
        return _fail(str(e))
    try:
        settings = _build_settings(args)
    except ValueError as e:
        return _fail(str(e))
    esptool = _make_esptool(args)

    shown = db_params.redact(settings)
    print("применяемые настройки:")
    for key in db_params.PARAM_SPECS:
        if key in shown:
            print(f"  {key:15} = {shown[key]}")
    print()

    failed = 0
    for name, port in targets:
        print(f"== provision {name} ({port}) via {args.via} ==")
        if args.via == "http":
            result = provision_mod.provision_http(port, settings)
        else:
            result = provision_mod.provision_nvs(port, settings, esptool=esptool,
                                                 verify=not args.no_verify)
        for line in result.log:
            print("  " + line)
        print(f"  итог: {'ok' if result.ok else 'FAIL'}"
              + (" (проверено чтением)" if result.verified else ""))
        if not result.ok:
            failed += 1
        print()
    return 1 if failed else 0


# ---------------------------------------------------------------- monitor


def cmd_monitor(args) -> int:
    try:
        port = nodes_mod.resolve_node(args.node, nodes_mod.load_registry(args.nodes_file))
    except nodes_mod.NodeError as e:
        return _fail(str(e))
    try:
        ser = _open_checked(port, args.baud)
    except RuntimeError as e:
        return _fail(str(e))
    try:
        monitor_mod.run_monitor(ser, duration=args.duration, interval=args.interval)
    finally:
        ser.close()
    return 0


# ---------------------------------------------------------------- link-test


def cmd_link_test(args) -> int:
    try:
        registry = nodes_mod.load_registry(args.nodes_file)
        ports = _collect_ports(args)
        if args.a:
            port_a = args.a
        elif "gnd" in registry:
            port_a = registry["gnd"].port
        elif ports:
            port_a = ports[0][1]
        else:
            return _fail("нет узла A: укажите --a PORT")
        port_b = args.b
        if not port_b:
            others = [p for _, p in ports if p != port_a]
            if not others:
                return _fail("нет второго узла: укажите --b PORT")
            port_b = others[0]
    except nodes_mod.NodeError as e:
        return _fail(str(e))

    try:
        ser_a = _open_checked(port_a, args.baud)
        ser_b = _open_checked(port_b, args.baud)
    except RuntimeError as e:
        return _fail(str(e))
    try:
        report = linktest.run_link_test(
            ser_a, ser_b, frames=args.frames, gap_s=args.gap_ms / 1000.0,
            drain_s=args.drain, min_delivery=args.min_delivery / 100.0,
            max_latency_ms=args.max_latency)
    finally:
        ser_a.close()
        ser_b.close()
    print(f"A = {port_a}, B = {port_b}")
    print(report.format())
    return 0 if report.passed else 1


# ---------------------------------------------------------------- cmd


def cmd_cmd(args) -> int:
    if args.action != "raw":
        return _fail(f"неизвестное действие {args.action!r} (поддерживается: raw)")
    try:
        port = nodes_mod.resolve_node(args.node, nodes_mod.load_registry(args.nodes_file))
        data = rawcmd.parse_data(args.data, as_hex=args.hex)
    except (nodes_mod.NodeError, rawcmd.CmdError) as e:
        return _fail(str(e))
    try:
        ser = _open_checked(port, args.baud)
    except RuntimeError as e:
        return _fail(str(e))
    try:
        response = rawcmd.run_raw(ser, data, wait_s=args.wait)
    finally:
        ser.close()
    print(f"отправлено {len(data)} байт, получено {len(response)} байт")
    if response:
        print(rawcmd.hexdump(response))
    return 0 if response else 1


# ---------------------------------------------------------------- argparse


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        prog="fleet",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--esptool", default=None, help="путь к esptool (или $FLEET_ESPTOOL)")
    ap.add_argument("--release-root", default=None,
                    help="каталог релиза DroneBridge (по умолчанию /tmp/dbesp32)")
    ap.add_argument("--nodes-file", default=None,
                    help="реестр узлов nodes.csv (по умолчанию tools/fleet/nodes.csv)")
    ap.add_argument("--baud", type=int, default=DEFAULT_BAUD,
                    help=f"baud serial-порта узла (по умолчанию {DEFAULT_BAUD})")

    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("doctor", help="состояние usbipd/портов, живые/мёртвые порты, рекомендации")
    p.add_argument("--no-probe", action="store_true", help="не проверять порты открытием")
    p.add_argument("--probe-timeout", type=float, default=10.0)
    p.set_defaults(func=cmd_doctor)

    p = sub.add_parser("discover", help="обнаружить узлы: чип/MAC, прошивка/режим/настройки")
    p.add_argument("nodes", nargs="*", help="узлы (имена/порты); без них — --all")
    p.add_argument("--all", action="store_true", help="все узлы реестра/порты")
    p.add_argument("--http", nargs="?", const=True, default=None,
                   metavar="HOST", help="допросить HTTP API узла (Wi-Fi режим)")
    p.set_defaults(func=cmd_discover)

    p = sub.add_parser("flash", help="полная прошивка узла: erase + write_flash (чип определяется сам)")
    p.add_argument("node", nargs="?", help="узел (имя/порт)")
    p.add_argument("--all", action="store_true", help="все узлы реестра/порты")
    p.add_argument("--fw", default="dronebridge",
                   help="'dronebridge' (релиз) или путь к каталогу с бинарями")
    p.add_argument("--variant", default=None,
                   help="вариант релиза (по умолчанию — имя чипа, напр. esp32s3)")
    p.add_argument("--no-erase", action="store_true", help="не стирать flash перед записью")
    p.add_argument("--provision", action="store_true",
                   help="после прошивки сразу применить настройки по умолчанию (одна команда для новой точки)")
    p.set_defaults(func=cmd_flash)

    p = sub.add_parser("provision", help="применить настройки без веб-морды (NVS-образ или HTTP)")
    p.add_argument("node", nargs="?", help="узел (имя/порт)")
    p.add_argument("--all", action="store_true", help="все узлы реестра/порты (одинаковые настройки)")
    p.add_argument("--set", dest="kv", action="append", default=[], metavar="key=value",
                   help="настройка, напр.: --set esp32_mode=espnow_gnd --set baud=57600")
    p.add_argument("--params", default=None, metavar="FILE.csv",
                   help="настройки из CSV (формат db_params.csv релиза)")
    p.add_argument("--via", choices=("nvs", "http"), default="nvs",
                   help="способ: nvs (образ в раздел настроек) или http (POST /api/settings)")
    p.add_argument("--no-verify", action="store_true", help="не читать раздел обратно после записи")
    p.add_argument("--no-secret", action="store_true", help="не подставлять секрет ESP-NOW по умолчанию")
    p.add_argument("--secret-file", default=None,
                   help=f"файл секрета (по умолчанию {db_params.DEFAULT_SECRET_FILE})")
    p.set_defaults(func=cmd_provision)

    p = sub.add_parser("monitor", help="снять трафик узла: MAVLink/CRSF статистика, LQ")
    p.add_argument("node", help="узел (имя/порт)")
    p.add_argument("--duration", type=float, default=None, help="секунды (по умолчанию до Ctrl+C)")
    p.add_argument("--interval", type=float, default=2.0, help="период строк статистики")
    p.set_defaults(func=cmd_monitor)

    p = sub.add_parser("link-test", help="тест эфира: кадры A->B и B->A, отчёт pass/fail")
    p.add_argument("--a", default=None, help="порт узла A (по умолчанию 'gnd' из реестра)")
    p.add_argument("--b", default=None, help="порт узла B (по умолчанию — первый свободный)")
    p.add_argument("--frames", type=int, default=50, help="кадров в каждую сторону")
    p.add_argument("--gap-ms", type=float, default=20.0, help="пауза между кадрами, мс")
    p.add_argument("--drain", type=float, default=1.0, help="время дослушивания хвоста, с")
    p.add_argument("--min-delivery", type=float, default=90.0, help="порог доставки, %%")
    p.add_argument("--max-latency", type=float, default=1000.0, help="порог задержки, мс")
    p.set_defaults(func=cmd_link_test)

    p = sub.add_parser("cmd", help="сырой вывод в узел для отладки")
    p.add_argument("node", help="узел (имя/порт)")
    p.add_argument("action", help="действие: raw")
    p.add_argument("data", help="данные: текст или hex (с --hex)")
    p.add_argument("--hex", action="store_true", help="трактовать данные как hex")
    p.add_argument("--wait", type=float, default=2.0, help="ждать ответ, с")
    p.set_defaults(func=cmd_cmd)

    return ap


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
