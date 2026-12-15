#pragma once

#include <array>
#include <cassert>
#include <cstdint>

template<unsigned Size, unsigned AllocPorts = 1, unsigned FreePorts = 1,
         bool RoundRobin = false, bool FreeFirst = true>
class VulIDPool {
    static_assert(Size && AllocPorts && FreePorts);
    std::array<bool, Size> busy{};
    uint32_t remaining = Size, cursor = 0;
    std::array<bool, AllocPorts> requests{}, grants{};
    std::array<uint32_t, AllocPorts> ids{};
    std::array<bool, FreePorts> releases{}, released{};
    std::array<uint32_t, FreePorts> targets{};
    bool clear = false;

    void applyFrees() {
        for (unsigned p = 0; p < FreePorts; ++p) {
            if (!released[p]) continue;
            busy[targets[p]] = false;
            ++remaining;
        }
    }
public:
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
        busy = {};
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
            released[p] = releases[p] && id < Size && busy[id];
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
            unsigned id = cursor;
            while (busy[id]) id = (id + 1) % Size;
            busy[id] = true;
            --remaining;
            ids[p] = id;
            if constexpr (RoundRobin) cursor = (id + 1) % Size;
        }
        if constexpr (!FreeFirst) applyFrees();
    }
};
