#pragma once

#include "../fixint.hpp"
#include <array>
#include <cassert>
#include <cstdint>

// Policy numbers match VulStaticMap and VulMap in map.sv.
template<class Key, class Value, class Traits, unsigned Sets, unsigned Ways,
         unsigned Policy, bool Sync, bool WriteFirst, bool HasValue,
         unsigned ReadPorts = 1, unsigned WritePorts = 1>
class VulMap {
    static constexpr unsigned FIFO = 0, MRU = 2;
    struct Entry {
        Key key{};
        Value value{};
        unsigned age = 0;
        bool valid = false;
    };
    using Row = std::array<Entry, Ways>;
    std::array<Row, Sets> rows{};
    enum class Op { None, Write, Erase, Clear };
    static_assert(ReadPorts > 0 && WritePorts > 0);
    struct Read {
        Key key{};
        Value value{};
        unsigned set = 0, way = Ways;
        bool pending = false;
    };
    struct Write {
        Op op = Op::None;
        Key key{};
        Value value{};
        unsigned set = 0, way = Ways;
    };
    std::array<Read, ReadPorts> reads{};
    std::array<Write, WritePorts> writes{};

    static unsigned index(const Key &key) {
        if constexpr (Sets == 1) return 0;
        const Int<Traits::width> bits(Traits::hash(key));
        if constexpr (Traits::width <= 64 || (Sets & (Sets - 1)) == 0) {
            return bits.template to<uint64_t>() % Sets;
        } else {
            // The remainder fits in 32 bits. Reduce two half-limbs per
            // iteration, including the zero-padded most significant limb.
            const auto words = bits.get_data();
            uint64_t rem = 0;
            for (auto i = words.size(); i-- > 0;) {
                rem = ((rem << 32) | (words[i] >> 32)) % Sets;
                rem = ((rem << 32) | uint32_t(words[i])) % Sets;
            }
            return rem;
        }
    }
    static unsigned find(const Row &row, const Key &key) {
        for (unsigned i = 0; i < Ways; ++i)
            if (row[i].valid && Traits::equal(row[i].key, key)) return i;
        return Ways;
    }
    static unsigned victim(const Row &row) {
        for (unsigned i = 0; i < Ways; ++i)
            if (!row[i].valid) return i;
        for (unsigned i = 0; i < Ways; ++i)
            if (row[i].age == (Policy == MRU ? 0 : Ways - 1)) return i;
        assert(false);
        return 0;
    }
    // Ages form a permutation, including empty slots.
    static void touch(Row &row, unsigned way) {
        const auto age = row[way].age;
        for (auto &e : row) if (e.age < age) ++e.age;
        row[way].age = 0;
    }
    void lookup(Read &r) {
        const auto &row = rows[r.set];
        r.way = find(row, r.key);
        if constexpr (Sync && HasValue) {
            if (r.way != Ways) r.value = row[r.way].value;
        }
    }
    void request(Read &r, const Key &key) {
        assert(!r.pending);
        r.pending = true;
        r.key = key;
        r.set = index(key);
    }
    void modify(unsigned port, Op op, const Key &key, const Value &value = {}) {
        auto &w = writes[port];
        assert(w.op == Op::None);
        w = {op, key, value};
    }
public:
    VulMap() {
        for (auto &row : rows)
            for (unsigned i = 0; i < Ways; ++i) row[i].age = i;
    }
    template<unsigned P = 0> requires (!Sync && P < ReadPorts)
    bool read(const Key &key) {
        request(reads[P], key);
        lookup(reads[P]);
        return reads[P].way != Ways;
    }
    template<unsigned P = 0> requires (Sync && P < ReadPorts)
    void readnext(const Key &key) { request(reads[P], key); }
    template<unsigned P = 0> requires (Sync && P < ReadPorts)
    bool hit() const { return reads[P].way != Ways; }
    template<unsigned P = 0> requires (HasValue && P < ReadPorts)
    Value value() const {
        assert(Sync || reads[P].pending);
        const auto &r = reads[P];
        if (r.way == Ways) return {};
        if constexpr (Sync) return r.value;
        // Asynchronous reads and value() see the same immutable row until commit.
        else return rows[r.set][r.way].value;
    }
    template<unsigned P = 0> requires (!HasValue && P < WritePorts)
    void writenext(const Key &key) { modify(P, Op::Write, key); }
    template<unsigned P = 0> requires (HasValue && P < WritePorts)
    void writenext(const Key &key, const Value &value) { modify(P, Op::Write, key, value); }
    template<unsigned P = 0> requires (P < WritePorts)
    void erasenext(const Key &key) { modify(P, Op::Erase, key); }
    template<unsigned P = 0> requires (P < WritePorts)
    void clrnext() { modify(P, Op::Clear, {}); }

    void apply_next_tick() {
        if constexpr (Sync) {
            for (auto &r : reads) {
                if (!r.pending) r.way = Ways;
                else if constexpr (!WriteFirst) lookup(r);
                else if constexpr (Ways > 1 && Policy != FIFO) r.way = find(rows[r.set], r.key);
            }
        }

        // Earlier writes participate in victim selection, same-cycle reads do not.
        for (auto &w : writes) {
            if (w.op == Op::None) continue;
            if (w.op == Op::Clear) {
                for (auto &row : rows) for (auto &e : row) e.valid = false;
                continue;
            }
            w.set = index(w.key);
            auto &row = rows[w.set];
            w.way = find(row, w.key);
            if (w.op == Op::Erase) {
                if (w.way != Ways) row[w.way].valid = false;
                continue;
            }
            const bool insert = w.way == Ways;
            if (insert) w.way = victim(row);
            if constexpr (Ways > 1) {
                if (insert || Policy != FIFO) touch(row, w.way);
            }
            auto &entry = row[w.way];
            entry.key = w.key;
            entry.value = w.value;
            entry.valid = true;
        }

        // Replay write promotions after read hits so writes remain most recent.
        if constexpr (Ways > 1 && Policy != FIFO) {
            for (const auto &r : reads)
                if (r.pending && r.way != Ways) touch(rows[r.set], r.way);
            for (const auto &w : writes)
                if (w.op == Op::Write) touch(rows[w.set], w.way);
        }
        for (auto &r : reads) {
            if constexpr (Sync && WriteFirst) {
                if (r.pending) lookup(r);
            }
            r.pending = false;
        }
        for (auto &w : writes) w.op = Op::None;
    }
};
