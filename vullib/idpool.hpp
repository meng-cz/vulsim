#pragma once

#include <array>
#include <bit>
#include <cassert>
#include <cstdint>

template<unsigned Size, unsigned AllocPorts = 1, unsigned FreePorts = 1,
         bool RoundRobin = false, bool FreeFirst = true>
class VulIDPool {
    static_assert(Size && AllocPorts && FreePorts);
    // Invalid tail bits are never available. Port arbitration still uses
    // the old allocation state to validate all simultaneous frees.
    static constexpr unsigned Words = 1 + (Size - 1) / 64;
    std::array<uint64_t, Words> free_bits{};
    static uint64_t bit(unsigned id) { return uint64_t{1} << (id % 64); }

    unsigned firstFree() const {
        unsigned word = cursor / 64;
        uint64_t bits = free_bits[word] & (~uint64_t{} << (cursor % 64));
        while (!bits) {
            if (++word == Words) word = 0;
            bits = free_bits[word];
        }
        return word * 64 + std::countr_zero(bits);
    }
    uint32_t remaining = Size, cursor = 0;
    std::array<bool, AllocPorts> requests{}, grants{};
    std::array<uint32_t, AllocPorts> ids{};
    std::array<bool, FreePorts> releases{}, released{};
    std::array<uint32_t, FreePorts> targets{};
    bool clear = false;

    void applyFrees() {
        for (unsigned p = 0; p < FreePorts; ++p) {
            if (!released[p]) continue;
            free_bits[targets[p]/64] |= bit(targets[p]);
            ++remaining;
        }
    }
public:
    VulIDPool() { reset(); }
    uint32_t available() const { return remaining; }
    void clrnext() { clear = true; }
    template<unsigned P = 0> requires (P < AllocPorts)
    void allocnext() { assert(!requests[P]); requests[P] = true; }
    template<unsigned P = 0> requires (P < AllocPorts)
    bool allocated() const { return grants[P]; }
    template<unsigned P = 0> requires (P < AllocPorts)
    uint32_t id() const { return ids[P]; }
    template<unsigned P = 0> requires (P < FreePorts)
    void freenext(uint32_t id) {
        assert(!releases[P]);
        targets[P] = id;
        releases[P] = true;
    }
    template<unsigned P = 0> requires (P < FreePorts)
    bool freed() const { return released[P]; }

    void reset() {
        free_bits.fill(~uint64_t{});
        if constexpr (Size % 64) free_bits.back() = bit(Size) - 1;
        remaining = Size;
        cursor = 0;
        clear = false;
        requests = {};
        grants = {};
        ids = {};
        releases = {};
        released = {};
    }
    void apply_next_tick() {
        if (clear) return reset();
        // Validate against the old state even when allocations are processed first.
        for (unsigned p = 0; p < FreePorts; ++p) {
            const auto id = targets[p];
            released[p] = releases[p] && id < Size && !(free_bits[id/64] & bit(id));
            for (unsigned i = 0; i < p; ++i)
                if (released[i] && targets[i] == id) released[p] = false;
            releases[p] = false;
        }
        if constexpr (FreeFirst) applyFrees();
        for (unsigned p = 0; p < AllocPorts; ++p) {
            grants[p] = requests[p] && remaining;
            requests[p] = false;
            ids[p] = 0;
            if (!grants[p]) continue;
            const unsigned id = firstFree();
            free_bits[id/64] &= ~bit(id);
            --remaining;
            ids[p] = id;
            if constexpr (RoundRobin) cursor = (id + 1) % Size;
        }
        if constexpr (!FreeFirst) applyFrees();
    }
};
