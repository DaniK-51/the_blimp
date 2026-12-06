#pragma once

// blimpnet: роутер — flood+дедупликация, ACK/повторы, фрагментация, соседи.
// Спецификация: docs/p2p-network.md.
//
// Модель сети: flood-маршрутизация (без таблиц маршрутов, v0). Кадр с
// dst != свой форвардится всем соседям с ttl-1; копия (src, seq) приложению не
// доставляется и по умолчанию не ретранслируется. Исключение для надёжности:
// повтор кадра с need_ack форвардится и пере-ACK'ается, иначе ретрансмиссия
// отправителя не пройдёт через дедуп-реле и multi-hop доставка с потерями
// сломается.
//
// Надёжность: need_ack -> получатель шлёт ACK (эхо seq); отправитель повторяет
// до ACK (по умолчанию 3 передачи x 500 мс). Свойства Transport::transmit:
// буфер кадра действителен только на время вызова.
//
// API под обе стороны: FC-прошивка (UART: on_bytes) и ESP (ESP-NOW: on_frame).
// Чистое ядро: без HAL/POSIX/stdio, без динамической памяти.

#include "core/net/net_codec.hpp"
#include "core/net/net_frag.hpp"
#include "core/net/net_transport.hpp"

namespace blimp::net {

// Протухание соседей по умолчанию: без HELLO дольше этого времени сосед
// удаляется из таблицы (см. NetConfig::neighbor_timeout_ms). Требование
// стенда: потеря соседа — не более 500 мс.
constexpr uint32_t kNeighborTimeoutDefaultMs = 400;

// Конфигурация узла (в прошивке — из blimp_config.h, интеграционный слой).
struct NetConfig {
    uint16_t node_id = kNodeBroadcast;  // уникален в сети (не 0xFFFF!)
    uint8_t ttl = 8;                    // стартовый TTL исходящих кадров
    uint8_t ack_attempts = 3;           // всего передач кадра с need_ack (>=1)
    uint32_t ack_timeout_ms = 500;      // пауза между повторами
    uint32_t neighbor_timeout_ms = kNeighborTimeoutDefaultMs;  // протухание соседей
    // Стартовое значение seq: после ребута счётчик начинается сначала, и
    // новые кадры совпадают со старыми (src, seq) в дедуп-кеше соседей —
    // задаём случайное (на железе — из RNG). На хосте по умолчанию 0.
    uint16_t seq_start = 0;
};

class Router {
public:
    static constexpr size_t kMaxPending = 8;       // кадры, ожидающие ACK
    static constexpr size_t kMaxNeighbors = 16;    // таблица соседей (HELLO)
    static constexpr size_t kDedupCacheSize = 32;  // кеш (src, seq)

    // Обработчик доставки приложению. Message.data валиден только на время
    // вызова (копируйте при необходимости).
    using DeliverFn = void (*)(void *ctx, const Message &msg);

    Router(const NetConfig &cfg, Transport &transport)
        : cfg_(cfg), transport_(transport)
    {
        seq_ = cfg.seq_start == kSeqInvalid ? 0 : cfg.seq_start;
    }

    /* ==================== Передача ==================== */

    // Отправляет сообщение (len <= 240) всем соседям (flood).
    // need_ack: кадр повторяется до ACK (3 x 500 мс по умолчанию); для
    // broadcast need_ack игнорируется (ACK'али бы все получатели).
    // Возвращает seq кадра или kSeqInvalid (нет места в очереди ACK/длина).
    uint16_t send(uint16_t dst, uint8_t type, const uint8_t *payload, size_t len,
                  bool need_ack = false)
    {
        if (len > kMaxPayload || (payload == nullptr && len > 0)) {
            return kSeqInvalid;
        }
        const bool ack = need_ack && dst != kNodeBroadcast;
        if (ack && free_pending() == 0) {
            ++stats_.send_failed;
            return kSeqInvalid;
        }
        Frame f;
        f.src = cfg_.node_id;
        f.dst = dst;
        f.ttl = cfg_.ttl;
        f.type = type;
        f.seq = take_seq();
        f.len = static_cast<uint8_t>(len);
        for (size_t i = 0; i < len; ++i) {
            f.payload[i] = payload[i];
        }
        f.set_need_ack(ack);
        uint8_t buf[kMaxFrameLen];
        const size_t n = encode_frame(f, buf, sizeof buf);
        if (n == 0) {
            return kSeqInvalid;
        }
        if (ack) {
            start_pending(dst, f.seq, buf, n);
        }
        transmit(buf, n);
        return f.seq;
    }

    // Длинное сообщение (до kMaxMessageLen байт): режется на фрагменты
    // (docs/p2p-network.md). need_ack — каждый фрагмент со своим ACK.
    // Возвращает seq последнего фрагмента или kSeqInvalid (не влезло/нет
    // места под ACK). При len <= 240 эквивалентна send().
    uint16_t send_long(uint16_t dst, uint8_t type, const uint8_t *payload,
                       size_t len, bool need_ack = false)
    {
        if (len <= kMaxPayload) {
            return send(dst, type, payload, len, need_ack);
        }
        if (payload == nullptr || len > kMaxMessageLen) {
            return kSeqInvalid;
        }
        const uint8_t total = frag_count(len);
        if (total > kMaxFragments) {
            return kSeqInvalid;
        }
        const bool ack = need_ack && dst != kNodeBroadcast;
        if (ack && free_pending() < total) {
            ++stats_.send_failed;
            return kSeqInvalid;
        }
        uint16_t last_seq = kSeqInvalid;
        for (uint8_t i = 0; i < total; ++i) {
            Frame f;
            f.src = cfg_.node_id;
            f.dst = dst;
            f.ttl = cfg_.ttl;
            f.type = type;
            f.seq = take_seq();
            f.set_need_ack(ack);
            f.set_fragment(true);
            const size_t n = make_frag_payload(type, payload, len, i, f.payload,
                                               kMaxPayload);
            if (n == 0) {
                return kSeqInvalid;
            }
            f.len = static_cast<uint8_t>(n);
            uint8_t buf[kMaxFrameLen];
            const size_t frame_len = encode_frame(f, buf, sizeof buf);
            if (frame_len == 0) {
                return kSeqInvalid;
            }
            if (ack) {
                start_pending(dst, f.seq, buf, frame_len);
            }
            transmit(buf, frame_len);
            ++stats_.frag_sent;
            last_seq = f.seq;
        }
        return last_seq;
    }

    // HELLO (broadcast): «я тут, моя роль/версия». Соседи запоминаются в
    // таблице (neighbor_count()/neighbor()).
    uint16_t send_hello(uint8_t role, uint8_t app_ver)
    {
        const uint8_t payload[2] = {role, app_ver};
        return send(kNodeBroadcast, kMsgHello, payload, sizeof payload);
    }

    /* ==================== Приём ==================== */

    // Побайтовый фид (UART-поток): кадры собираются из фрагментов потока.
    // Возвращает число сообщений, доставленных приложению.
    size_t on_bytes(const uint8_t *data, size_t len)
    {
        parser_.feed(data, len);
        size_t delivered = 0;
        Frame f;
        while (parser_.pop(&f)) {
            delivered += process_frame(f);
        }
        stats_.crc_errors = parser_.stats().crc_errors;
        return delivered;
    }

    // Покадровый фид (ESP-NOW/UDP): data — один готовый кадр blimpnet.
    // Возвращает число сообщений, доставленных приложению.
    size_t on_frame(const uint8_t *data, size_t len)
    {
        Frame f;
        if (!decode_frame(data, len, &f)) {
            ++stats_.crc_errors;
            return 0;
        }
        return process_frame(f);
    }

    /* ==================== Время ==================== */

    // Тик монотонного времени: ретрансмиссии need_ack, протухание соседей и
    // неполных сборок. now_ms — монотонные миллисекунды (wraparound учтён).
    // Приём использует время последнего tick().
    void tick(uint32_t now_ms)
    {
        now_ms_ = now_ms;
        for (size_t i = 0; i < kMaxPending; ++i) {
            Pending &p = pending_[i];
            if (!p.active || !time_reached(now_ms, p.deadline_ms)) {
                continue;
            }
            if (p.retries_left > 0) {
                --p.retries_left;
                p.deadline_ms = now_ms + cfg_.ack_timeout_ms;
                transmit(p.frame, p.frame_len);
                ++stats_.retransmits;
            } else {
                p.active = false;
                ++stats_.send_failed;
            }
        }
        reassembler_.tick(now_ms);
        for (size_t i = 0; i < kMaxNeighbors; ++i) {
            if (neighbors_[i].active &&
                now_ms - neighbors_[i].entry.last_seen_ms >
                    cfg_.neighbor_timeout_ms) {
                neighbors_[i].active = false;
            }
        }
    }

    /* ==================== Доставка приложению ==================== */

    void set_deliver(DeliverFn fn, void *ctx)
    {
        deliver_fn_ = fn;
        deliver_ctx_ = ctx;
    }

    /* ==================== Состояние/отладка ==================== */

    const NetStats &stats() const { return stats_; }
    const Reassembler::Stats &frag_stats() const { return reassembler_.stats(); }

    // Число активных соседей (из HELLO).
    size_t neighbor_count() const
    {
        size_t n = 0;
        for (size_t i = 0; i < kMaxNeighbors; ++i) {
            if (neighbors_[i].active) {
                ++n;
            }
        }
        return n;
    }

    // Сосед по индексу 0..neighbor_count()-1; false — индекс мимо.
    bool neighbor(size_t index, Neighbor &out) const
    {
        size_t n = 0;
        for (size_t i = 0; i < kMaxNeighbors; ++i) {
            if (!neighbors_[i].active) {
                continue;
            }
            if (n == index) {
                out = neighbors_[i].entry;
                return true;
            }
            ++n;
        }
        return false;
    }

    // Кадры, ожидающие ACK (в т.ч. отложенные повторы).
    size_t pending_count() const
    {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPending; ++i) {
            if (pending_[i].active) {
                ++n;
            }
        }
        return n;
    }

private:
    /* ==================== Приём: обработка кадра ==================== */

    size_t process_frame(const Frame &f)
    {
        ++stats_.rx_frames;

        if (f.src == cfg_.node_id) {
            ++stats_.own_dropped;  // собственный кадр, вернувшийся петлёй
            return 0;
        }
        if (f.ttl == 0) {
            ++stats_.ttl_dropped;
            return 0;
        }

        const bool to_self = (f.dst == cfg_.node_id);
        const bool broadcast = (f.dst == kNodeBroadcast);

        // ACK на свой кадр: закрыть повтор, не доставлять и не форвардить.
        if (f.type == kMsgAck && to_self) {
            mark_seen(f.src, f.seq);
            on_ack(f);
            return 0;
        }

        if (seen(f.src, f.seq)) {
            ++stats_.dup_dropped;
            // Дубликат: приложению не доставляем. Но повтор need_ack — это
            // ретрансмиссия: пере-ACK'аем / форвардируем, иначе end-to-end
            // надёжность через дедуп-реле сломается.
            if (f.need_ack()) {
                if (to_self) {
                    send_ack(f);
                } else {
                    forward(f);
                }
            }
            return 0;
        }
        mark_seen(f.src, f.seq);

        if (f.type == kMsgHello) {
            note_hello(f);
        }

        size_t delivered = 0;
        if (to_self || broadcast) {
            if (to_self && f.need_ack()) {
                send_ack(f);
            }
            if (f.type == kMsgHello) {
                // HELLO потребляется роутером (таблица соседей); приложению
                // не доставляется — соседи смотрят через neighbor().
            } else if (f.is_fragment()) {
                FragHeader fh;
                if (!parse_frag_payload(f, &fh)) {
                    ++stats_.frag_dropped;
                    return 0;  // битый фрагмент никому не нужен
                }
                if (reassembler_.push(f, now_ms_)) {
                    deliver(reassembler_.message());
                    ++delivered;
                    ++stats_.frag_reassembled;
                }
            } else {
                Message m;
                m.src = f.src;
                m.dst = f.dst;
                m.type = f.type;
                m.seq = f.seq;
                m.was_fragmented = false;
                m.data = f.payload;
                m.len = f.len;
                deliver(m);
                ++delivered;
            }
        }
        if (!to_self) {
            forward(f);  // чужой или broadcast — дальше по сети
        }
        return delivered;
    }

    void deliver(const Message &m)
    {
        ++stats_.delivered;
        if (deliver_fn_ != nullptr) {
            deliver_fn_(deliver_ctx_, m);
        }
    }

    // Форвардинг кадра всем соседям с ttl-1.
    void forward(const Frame &f)
    {
        if (f.ttl <= 1) {
            ++stats_.ttl_dropped;
            return;
        }
        Frame g = f;
        --g.ttl;
        uint8_t buf[kMaxFrameLen];
        const size_t n = encode_frame(g, buf, sizeof buf);
        if (n > 0) {
            transmit(buf, n);
            ++stats_.forwarded;
        }
    }

    // ACK: направление обратное, seq — эхо seq принятого кадра.
    void send_ack(const Frame &f)
    {
        Frame ack;
        ack.src = cfg_.node_id;
        ack.dst = f.src;
        ack.ttl = cfg_.ttl;
        ack.type = kMsgAck;
        ack.seq = f.seq;
        ack.len = 0;
        uint8_t buf[kMaxFrameLen];
        const size_t n = encode_frame(ack, buf, sizeof buf);
        if (n > 0) {
            transmit(buf, n);
            ++stats_.ack_sent;
        }
    }

    void on_ack(const Frame &f)
    {
        for (size_t i = 0; i < kMaxPending; ++i) {
            Pending &p = pending_[i];
            if (p.active && p.dst == f.src && p.seq == f.seq) {
                p.active = false;
                ++stats_.acked;
                return;
            }
        }
    }

    void note_hello(const Frame &f)
    {
        if (f.len < 2) {
            return;
        }
        NeighborSlot *slot = nullptr;
        for (size_t i = 0; i < kMaxNeighbors; ++i) {
            if (neighbors_[i].active && neighbors_[i].entry.node_id == f.src) {
                slot = &neighbors_[i];
                break;
            }
        }
        if (slot == nullptr) {
            NeighborSlot *oldest = nullptr;
            for (size_t i = 0; i < kMaxNeighbors; ++i) {
                if (!neighbors_[i].active) {
                    slot = &neighbors_[i];
                    break;
                }
                if (oldest == nullptr ||
                    neighbors_[i].entry.last_seen_ms < oldest->entry.last_seen_ms) {
                    oldest = &neighbors_[i];
                }
            }
            if (slot == nullptr) {
                slot = oldest;
            }
            slot->entry = Neighbor{};
        }
        slot->active = true;
        slot->entry.node_id = f.src;
        slot->entry.role = f.payload[0];
        slot->entry.app_ver = f.payload[1];
        slot->entry.hops = (f.ttl <= cfg_.ttl)
                               ? static_cast<uint8_t>(cfg_.ttl - f.ttl)
                               : uint8_t{0};
        slot->entry.last_seen_ms = now_ms_;
        ++slot->entry.hello_count;
    }

    /* ==================== Дедупликация (src, seq) ==================== */

    bool seen(uint16_t src, uint16_t seq) const
    {
        for (size_t i = 0; i < kDedupCacheSize; ++i) {
            if (dedup_[i].used && dedup_[i].src == src && dedup_[i].seq == seq) {
                return true;
            }
        }
        return false;
    }

    void mark_seen(uint16_t src, uint16_t seq)
    {
        DedupEntry *slot = nullptr;
        for (size_t i = 0; i < kDedupCacheSize; ++i) {
            if (dedup_[i].used && dedup_[i].src == src && dedup_[i].seq == seq) {
                dedup_[i].stamp = ++dedup_stamp_;
                return;
            }
            if (!dedup_[i].used && slot == nullptr) {
                slot = &dedup_[i];
            }
        }
        if (slot == nullptr) {
            // Кеш полон: вытесняем самый старый (LRU по stamp).
            for (size_t i = 0; i < kDedupCacheSize; ++i) {
                if (slot == nullptr || dedup_[i].stamp < slot->stamp) {
                    slot = &dedup_[i];
                }
            }
        }
        slot->used = true;
        slot->src = src;
        slot->seq = seq;
        slot->stamp = ++dedup_stamp_;
    }

    /* ==================== Повторы (need_ack) ==================== */

    struct Pending {
        bool active = false;
        uint16_t dst = 0;
        uint16_t seq = 0;
        uint8_t retries_left = 0;
        uint32_t deadline_ms = 0;
        uint8_t frame_len = 0;
        uint8_t frame[kMaxFrameLen] = {};
    };

    size_t free_pending() const
    {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPending; ++i) {
            if (!pending_[i].active) {
                ++n;
            }
        }
        return n;
    }

    void start_pending(uint16_t dst, uint16_t seq, const uint8_t *frame, size_t len)
    {
        for (size_t i = 0; i < kMaxPending; ++i) {
            if (pending_[i].active) {
                continue;
            }
            Pending &p = pending_[i];
            p.active = true;
            p.dst = dst;
            p.seq = seq;
            const uint8_t attempts = cfg_.ack_attempts == 0 ? 1 : cfg_.ack_attempts;
            p.retries_left = static_cast<uint8_t>(attempts - 1);
            p.deadline_ms = now_ms_ + cfg_.ack_timeout_ms;
            p.frame_len = static_cast<uint8_t>(len);
            for (size_t k = 0; k < len; ++k) {
                p.frame[k] = frame[k];
            }
            return;
        }
    }

    /* ==================== Прочее ==================== */

    void transmit(const uint8_t *buf, size_t len)
    {
        if (transport_.transmit(buf, len)) {
            ++stats_.tx_frames;
        } else {
            ++stats_.tx_errors;
        }
    }

    uint16_t take_seq()
    {
        const uint16_t s = seq_++;
        if (seq_ == kSeqInvalid) {
            seq_ = 0;
        }
        return s;
    }

    // Сравнение таймстампов с учётом wraparound uint32.
    static bool time_reached(uint32_t now_ms, uint32_t deadline_ms)
    {
        return static_cast<int32_t>(now_ms - deadline_ms) >= 0;
    }

    struct DedupEntry {
        bool used = false;
        uint16_t src = 0;
        uint16_t seq = 0;
        uint32_t stamp = 0;
    };

    struct NeighborSlot {
        bool active = false;
        Neighbor entry;
    };

    NetConfig cfg_;
    Transport &transport_;

    Parser parser_;
    Reassembler reassembler_;

    DedupEntry dedup_[kDedupCacheSize] = {};
    uint32_t dedup_stamp_ = 0;

    Pending pending_[kMaxPending];
    NeighborSlot neighbors_[kMaxNeighbors];
    uint16_t seq_ = 0;
    uint32_t now_ms_ = 0;

    DeliverFn deliver_fn_ = nullptr;
    void *deliver_ctx_ = nullptr;

    NetStats stats_;
};

}  // namespace blimp::net
