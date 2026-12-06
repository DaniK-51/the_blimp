#pragma once

// blimpnet — лёгкий P2P-протокол бортовой сети (единый для FC, ESP, базы).
// Зонтик: все модули ядра. Спецификация: docs/p2p-network.md.

#include "core/net/net_codec.hpp"
#include "core/net/net_fanout.hpp"
#include "core/net/net_frag.hpp"
#include "core/net/net_mem.hpp"
#include "core/net/net_node.hpp"
#include "core/net/net_ota.hpp"
#include "core/net/net_router.hpp"
#include "core/net/net_transport.hpp"
#include "core/net/net_types.hpp"
