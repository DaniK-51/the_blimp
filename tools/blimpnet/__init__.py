"""blimpnet — лёгкий P2P-протокол бортовой сети (Python-зеркало C++ ядра).

Байт-в-байт совместим с src/core/net/ (FC, ESP): те же кадры, те же
golden-векторы (tools/blimpnet/tests/test_golden.py ==
tests/test_net_golden.cpp). Спецификация: docs/p2p-network.md.
"""

from .codec import (
    CRC_LEN,
    FLAG_FRAGMENT,
    FLAG_NEED_ACK,
    HEADER_LEN,
    MAX_FRAME_LEN,
    MAX_PAYLOAD,
    NODE_BASE,
    NODE_BROADCAST,
    SEQ_INVALID,
    SYNC,
    Frame,
    MsgType,
    ParserStats,
    StreamParser,
    crc16_ccitt_false,
    decode_frame,
    encode_frame,
)
from .frag import (
    FRAG_CHUNK_SIZE,
    FRAG_HEADER_LEN,
    MAX_FRAGMENTS,
    MAX_MESSAGE_LEN,
    FragHeader,
    Message,
    Reassembler,
    frag_count,
    make_frag_payload,
    parse_frag_payload,
)
from .router import (
    MAX_NEIGHBORS,
    MAX_PENDING,
    Neighbor,
    NetConfig,
    NetStats,
    Router,
)
from .memnet import Fanout, Medium, Port

__version__ = "0.1.0"

__all__ = [
    "CRC_LEN", "FLAG_FRAGMENT", "FLAG_NEED_ACK", "FRAG_CHUNK_SIZE",
    "FRAG_HEADER_LEN", "HEADER_LEN", "MAX_FRAME_LEN", "MAX_FRAGMENTS",
    "MAX_MESSAGE_LEN", "MAX_NEIGHBORS", "MAX_PAYLOAD", "MAX_PENDING",
    "NODE_BASE", "NODE_BROADCAST", "SEQ_INVALID", "SYNC",
    "FragHeader", "Frame", "Message", "MsgType", "Neighbor", "NetConfig",
    "NetStats", "ParserStats", "Reassembler", "Router", "StreamParser",
    "crc16_ccitt_false", "decode_frame", "encode_frame", "frag_count",
    "make_frag_payload", "parse_frag_payload", "Fanout", "Medium", "Port",
]
