#pragma once

// blimpnet: кодирование/декодирование кадра и потоковый парсер (UART-путь).
// Спецификация: docs/p2p-network.md.
//
// Кадр: [sync][ver/flags][src LE][dst LE][ttl][type][seq LE][len][payload][crc16 LE].
// crc16 — CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) по заголовку+payload.
// Парсер устойчив к мусору: resync по sync-байту после любой ошибки CRC/длины,
// в том числе внутри отброшенного кадра. Буферы фиксированные.

#include "core/net/net_types.hpp"

namespace blimp::net {

/* ==================== CRC-16/CCITT-FALSE ==================== */

// Побайтное обновление: crc = update(crc, byte).
inline uint16_t crc16_ccitt_false_update(uint16_t crc, uint8_t byte)
{
    crc = static_cast<uint16_t>(crc ^ (static_cast<uint16_t>(byte) << 8));
    for (int i = 0; i < 8; ++i) {
        crc = (crc & 0x8000U) != 0
                  ? static_cast<uint16_t>((crc << 1) ^ 0x1021U)
                  : static_cast<uint16_t>(crc << 1);
    }
    return crc;
}

// CRC по буферу (init 0xFFFF).
inline uint16_t crc16_ccitt_false(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc = crc16_ccitt_false_update(crc, data[i]);
    }
    return crc;
}

/* ==================== Кодирование/декодирование ==================== */

// Кодирует кадр в буфер: 11 байт заголовка + payload + crc16 (LE).
// Возвращает длину кадра (11 + len + 2) или 0: len > kMaxPayload / cap мало.
inline size_t encode_frame(const Frame &f, uint8_t *out, size_t cap)
{
    const size_t total = kHeaderLen + f.len + kCrcLen;
    if (out == nullptr || f.len > kMaxPayload || cap < total) {
        return 0;
    }
    out[kOffSync] = kSyncByte;
    out[kOffVerFlags] = f.ver_flags;
    out[kOffSrc] = static_cast<uint8_t>(f.src & 0xFF);
    out[kOffSrc + 1] = static_cast<uint8_t>((f.src >> 8) & 0xFF);
    out[kOffDst] = static_cast<uint8_t>(f.dst & 0xFF);
    out[kOffDst + 1] = static_cast<uint8_t>((f.dst >> 8) & 0xFF);
    out[kOffTtl] = f.ttl;
    out[kOffType] = f.type;
    out[kOffSeq] = static_cast<uint8_t>(f.seq & 0xFF);
    out[kOffSeq + 1] = static_cast<uint8_t>((f.seq >> 8) & 0xFF);
    out[kOffLen] = f.len;
    for (size_t i = 0; i < f.len; ++i) {
        out[kHeaderLen + i] = f.payload[i];
    }
    const uint16_t crc = crc16_ccitt_false(out, kHeaderLen + f.len);
    out[kHeaderLen + f.len] = static_cast<uint8_t>(crc & 0xFF);
    out[kHeaderLen + f.len + 1] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    return total;
}

// Декодирует и валидирует готовый кадр (путь ESP-NOW/UDP: кадр = пакет).
// false: мусор, несовпадение длины, ошибка CRC или версия != 0.
// Резервные биты ver/flags игнорируются. out не изменяется при отказе.
inline bool decode_frame(const uint8_t *data, size_t len, Frame *out)
{
    if (data == nullptr || out == nullptr) {
        return false;
    }
    if (len < kHeaderLen + kCrcLen || len > kMaxFrameLen) {
        return false;
    }
    if (data[kOffSync] != kSyncByte) {
        return false;
    }
    const uint8_t plen = data[kOffLen];
    if (plen > kMaxPayload || kHeaderLen + plen + kCrcLen != len) {
        return false;
    }
    const uint16_t crc_wire = static_cast<uint16_t>(
        static_cast<uint16_t>(data[kHeaderLen + plen]) |
        (static_cast<uint16_t>(data[kHeaderLen + plen + 1]) << 8));
    if (crc16_ccitt_false(data, kHeaderLen + plen) != crc_wire) {
        return false;
    }
    const uint8_t ver = static_cast<uint8_t>((data[kOffVerFlags] & kVersionMask) >> kVersionShift);
    if (ver != 0) {
        return false;
    }
    out->ver_flags = data[kOffVerFlags];
    out->src = static_cast<uint16_t>(static_cast<uint16_t>(data[kOffSrc]) |
                                     (static_cast<uint16_t>(data[kOffSrc + 1]) << 8));
    out->dst = static_cast<uint16_t>(static_cast<uint16_t>(data[kOffDst]) |
                                     (static_cast<uint16_t>(data[kOffDst + 1]) << 8));
    out->ttl = data[kOffTtl];
    out->type = data[kOffType];
    out->seq = static_cast<uint16_t>(static_cast<uint16_t>(data[kOffSeq]) |
                                     (static_cast<uint16_t>(data[kOffSeq + 1]) << 8));
    out->len = plen;
    for (size_t i = 0; i < plen; ++i) {
        out->payload[i] = data[kHeaderLen + i];
    }
    return true;
}

/* ==================== Потоковый парсер ==================== */

// Собирает кадры из байтового потока (UART). Готовые кадры складываются в
// очередь (никогда ничего не теряется); забирать — pop(). Мусор и битые кадры
// отбрасываются с resync по sync-байту внутри отброшенных данных.
class Parser {
public:
    static constexpr size_t kQueueLen = 4;

    // Счётчики потока (для телеметрии/отладки и тестов).
    struct Stats {
        uint32_t bytes = 0;          // байт подано
        uint32_t frames_ok = 0;      // валидных кадров разобрано
        uint32_t crc_errors = 0;     // отброшено по CRC
        uint32_t length_errors = 0;  // отброшено по недопустимой длине
        uint32_t version_errors = 0; // отброшено: версия != 0
        uint32_t junk_bytes = 0;     // байт мусора до sync отброшено
    };

    // Подаёт кусок потока (может быть разорван между вызовами).
    void feed(const uint8_t *data, size_t len)
    {
        if (data == nullptr) {
            return;
        }
        for (size_t i = 0; i < len; ++i) {
            feed(data[i]);
        }
    }

    void feed(uint8_t byte)
    {
        ++stats_.bytes;
        if (used_ >= kMaxFrameLen) {
            // Недостижимо (кадр разбирается до переполнения), но защищаемся.
            consume(1);
        }
        buf_[used_++] = byte;
        drain();
    }

    // Достаёт готовый кадр; false — очередь пуста.
    bool pop(Frame *out)
    {
        if (out == nullptr || q_count_ == 0) {
            return false;
        }
        *out = queue_[q_head_];
        q_head_ = static_cast<uint8_t>((q_head_ + 1) % kQueueLen);
        --q_count_;
        drain();  // освободилось место в очереди
        return true;
    }

    const Stats &stats() const { return stats_; }

    // Полный сброс: буфер, очередь и статистика.
    void reset()
    {
        used_ = 0;
        q_head_ = 0;
        q_count_ = 0;
        stats_ = Stats{};
    }

private:
    // Сдвиг буфера на n байт влево (отбрасывает обработанные байты).
    void consume(size_t n)
    {
        if (n >= used_) {
            used_ = 0;
            return;
        }
        for (size_t i = 0; i < used_ - n; ++i) {
            buf_[i] = buf_[i + n];
        }
        used_ = static_cast<uint16_t>(used_ - n);
    }

    // Разбор накопленного: мусор -> кандидат -> ошибка/кадр; повторяет, пока
    // есть готовые кадры (в очередь) или данные.
    void drain()
    {
        for (;;) {
            if (q_count_ == kQueueLen) {
                return;  // очередь полна: ждём pop()
            }
            // 1. Отбросить мусор до sync-байта.
            size_t start = 0;
            while (start < used_ && buf_[start] != kSyncByte) {
                ++start;
            }
            if (start > 0) {
                stats_.junk_bytes += static_cast<uint32_t>(start);
                consume(start);
            }
            if (used_ < kHeaderLen) {
                return;
            }
            // 2. Длина payload из заголовка.
            const uint8_t plen = buf_[kOffLen];
            if (plen > kMaxPayload) {
                ++stats_.length_errors;
                consume(1);  // resync внутри «кадра»
                continue;
            }
            const size_t total = kHeaderLen + plen + kCrcLen;
            if (used_ < total) {
                return;  // кадр ещё не полон
            }
            // 3. CRC по заголовку+payload.
            const uint16_t crc_wire = static_cast<uint16_t>(
                static_cast<uint16_t>(buf_[kHeaderLen + plen]) |
                (static_cast<uint16_t>(buf_[kHeaderLen + plen + 1]) << 8));
            if (crc16_ccitt_false(buf_, kHeaderLen + plen) != crc_wire) {
                ++stats_.crc_errors;
                consume(1);
                continue;
            }
            // 4. Валидный кадр — в очередь.
            Frame &f = queue_[(q_head_ + q_count_) % kQueueLen];
            const uint8_t ver =
                static_cast<uint8_t>((buf_[kOffVerFlags] & kVersionMask) >> kVersionShift);
            if (ver != 0) {
                ++stats_.version_errors;
                consume(1);
                continue;
            }
            if (!decode_frame(buf_, total, &f)) {
                ++stats_.version_errors;
                consume(1);
                continue;
            }
            ++q_count_;
            ++stats_.frames_ok;
            consume(total);
        }
    }

    // Буфер кандидата: максимальный кадр (253 байта) целиком.
    uint8_t buf_[kMaxFrameLen] = {};
    uint16_t used_ = 0;

    Frame queue_[kQueueLen] = {};
    uint8_t q_head_ = 0;
    uint8_t q_count_ = 0;

    Stats stats_;
};

}  // namespace blimp::net
