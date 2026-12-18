#pragma once

#include "../fixint.hpp"
#include <array>
#include <cassert>
#include <cstdint>

template<class Key, class Value, class Traits, bool HasValue, unsigned Depth,
         unsigned ReadPorts = 1, unsigned WritePorts = 1, unsigned PriorityBits = Traits::width,
         bool MinFirst = false, bool WriteFirst = false>
class VulPriorityQueue {
    static_assert(Depth && ReadPorts && WritePorts && PriorityBits && PriorityBits <= Traits::width);
    struct Entry {
        Int<PriorityBits> rank{};
        Key key{};
        Value value{};
    };
    enum class Read { None, Peek, Pop };
    std::array<Entry, Depth> entries{};
    uint32_t used = 0;
    std::array<Read, ReadPorts> reads{};
    std::array<Entry, ReadPorts> results{};
    std::array<bool, ReadPorts> hits{};
    std::array<Entry, WritePorts> writes{};
    std::array<bool, WritePorts> pending{}, inserted{};
    bool clear = false;

    void push(unsigned port, const Key &key, const Value &value) {
        assert(!pending[port]);
        pending[port] = true;
        writes[port] = {Int<PriorityBits>(Traits::hash(key)), key, value};
    }
    void applyReads() {
        for (unsigned p = 0; p < ReadPorts; ++p) {
            hits[p] = reads[p] != Read::None && used;
            results[p] = hits[p] ? entries[0] : Entry{};
            if (hits[p] && reads[p] == Read::Pop) {
                --used;
                for (unsigned i = 0; i < used; ++i) entries[i] = entries[i + 1];
            }
            reads[p] = Read::None;
        }
    }
    void applyWrites() {
        for (unsigned p = 0; p < WritePorts; ++p) {
            inserted[p] = pending[p] && used < Depth;
            pending[p] = false;
            if (!inserted[p]) continue;
            // Shift only strictly lower-priority entries, keeping ties in FIFO order.
            unsigned i = used++;
            const auto rank = writes[p].rank;
            while (i && (MinFirst ? rank < entries[i - 1].rank : rank > entries[i - 1].rank)) {
                entries[i] = entries[i - 1];
                --i;
            }
            entries[i] = writes[p];
        }
    }
public:
    uint32_t size() const { return used; }
    bool empty() const { return !used; }
    bool full() const { return used == Depth; }
    void clrnext() { clear = true; }
    template<unsigned P = 0> requires (P < ReadPorts)
    void peeknext() { assert(reads[P] == Read::None); reads[P] = Read::Peek; }
    template<unsigned P = 0> requires (P < ReadPorts)
    void popnext() { assert(reads[P] == Read::None); reads[P] = Read::Pop; }
    template<unsigned P = 0> requires (P < ReadPorts)
    bool valid() const { return hits[P]; }
    template<unsigned P = 0> requires (P < ReadPorts)
    Key key() const { return results[P].key; }
    template<unsigned P = 0> requires (HasValue && P < ReadPorts)
    Value value() const { return results[P].value; }
    template<unsigned P = 0> requires (!HasValue && P < WritePorts)
    void pushnext(const Key &key) { push(P, key, {}); }
    template<unsigned P = 0> requires (HasValue && P < WritePorts)
    void pushnext(const Key &key, const Value &value) { push(P, key, value); }
    template<unsigned P = 0> requires (P < WritePorts)
    bool accepted() const { return inserted[P]; }

    void reset() {
        used = 0;
        clear = false;
        reads = {};
        hits = {};
        results = {};
        pending = {};
        inserted = {};
    }
    void apply_next_tick() {
        if (clear) return reset();
        if constexpr (WriteFirst) applyWrites();
        applyReads();
        if constexpr (!WriteFirst) applyWrites();
    }
};
