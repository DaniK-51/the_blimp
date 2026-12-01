"""Реестр узлов сети: имя -> порт (и usbipd busid).

Файл реестра — tools/fleet/nodes.csv (не обязателен):

    name,port,busid
    gnd,/dev/ttyACM0,1-7
    air1,/dev/ttyACM1,1-8

Правила разрешения узла (resolve_node):
  - '/dev/...' или 'COM*' — используется как порт напрямую;
  - иначе имя ищется в реестре;
  - --all — все порты из реестра (если есть) либо все найденные serial-порты.
"""

from __future__ import annotations

import csv
from dataclasses import dataclass
from pathlib import Path

FLEET_DIR = Path(__file__).resolve().parent
DEFAULT_REGISTRY = FLEET_DIR / "nodes.csv"


@dataclass(frozen=True)
class NodeDef:
    name: str
    port: str
    busid: str = ""


class NodeError(Exception):
    """Неизвестный узел / плохой реестр."""


def load_registry(path: str | Path | None = None) -> dict[str, NodeDef]:
    """Загрузить реестр узлов; отсутствующий файл = пустой реестр."""
    p = Path(path) if path else DEFAULT_REGISTRY
    nodes: dict[str, NodeDef] = {}
    if not p.exists():
        return nodes
    with p.open() as f:
        reader = csv.reader(f)
        for lineno, row in enumerate(reader, 1):
            if not row or row[0].strip().startswith("#") or row[0].strip() == "name":
                continue
            if len(row) < 2 or not row[0].strip() or not row[1].strip():
                raise NodeError(f"{p}:{lineno}: ожидается name,port[,busid]")
            nodes[row[0].strip()] = NodeDef(
                name=row[0].strip(), port=row[1].strip(),
                busid=row[2].strip() if len(row) > 2 else "")
    return nodes


def looks_like_port(name: str) -> bool:
    return name.startswith("/dev/") or name.upper().startswith("COM")


def resolve_node(name: str, registry: dict[str, NodeDef] | None = None) -> str:
    """Имя узла или путь порта -> путь порта."""
    if looks_like_port(name):
        return name
    registry = registry if registry is not None else load_registry()
    if name in registry:
        return registry[name].port
    known = ", ".join(sorted(registry)) or "(реестр пуст: tools/fleet/nodes.csv)"
    raise NodeError(f"неизвестный узел {name!r}; известные: {known}")


def all_nodes(registry: dict[str, NodeDef] | None = None) -> list[NodeDef]:
    """Все узлы реестра; пустой список — реестра нет (нужен --all по портам)."""
    registry = registry if registry is not None else load_registry()
    return list(registry.values())
