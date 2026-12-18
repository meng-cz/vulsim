#pragma once

#include "../fixint.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <type_traits>

// The queue owns both states. Endpoints are lightweight handles copied once
// during hierarchy binding. Only commit changes the readable snapshot.
namespace vulasync {
template<class T, unsigned W>
using Batch = std::conditional_t<W == 1, T, std::array<T,W>>;

template<class T, unsigned W>
struct State {
    uint8_t available = 0;
    bool called = false;
    uint8_t count = 0;
    Batch<T,W> data{};
};

template<class T, unsigned W>
class Enq {
    State<T,W> *state = nullptr;
public:
    Enq() = default;
    explicit Enq(State<T,W> &s) : state(&s) {}
    uint8_t ready() const { return state->available; }
    void enq(const Batch<T,W> &data, uint8_t num = W) {
        assert(!state->called && num <= ready() && "ASYNCQUEUE invalid enq");
        state->called = true;
        state->count = num;
        state->data = data;
    }
    void enq(const Batch<T,W> &data, const Int<W> &mask) {
        if constexpr (W == 1) {
            enq(data, mask.template to<uint8_t>());
        } else {
            Batch<T,W> compact{};
            uint8_t count = 0;
            for (unsigned i = 0; i < W; ++i)
                if (mask.pick(i)) compact[count++] = data[i];
            enq(compact, count);
        }
    }
};

template<class T, unsigned W>
class Deq {
    State<T,W> *state = nullptr;
public:
    Deq() = default;
    explicit Deq(State<T,W> &s) : state(&s) {}
    uint8_t valid() const { return state->available; }
    Batch<T,W> deq() {
        assert(!state->called && valid() && "ASYNCQUEUE invalid deq");
        state->called = true;
        state->count = valid();
        return state->data;
    }
};

// In an ideal digital simulation each stage samples a contiguous prefix of
// the per-slot toggles. Unsigned distances stay exact across counter wrap.
struct Crossing {
    uint32_t written = 0, taken = 0;
    uint32_t sampled_written = 0, sampled_taken = 0;
};
struct Related {};

template<class T, unsigned Depth, unsigned E, unsigned D, bool CDC = false>
class Queue {
    State<T,E> write;
    State<T,D> read;
    std::array<T,Depth> mem{};
    unsigned head = 0, tail = 0, size = 0;
    [[no_unique_address]] std::conditional_t<CDC,Crossing,Related> sync;

    static unsigned advance(unsigned pos, unsigned n) {
        const unsigned next = pos + n;
        return next >= Depth ? next - Depth : next;
    }
    void publish(unsigned free, unsigned visible) {
        write.available = free < E ? free : E;
        const unsigned lanes = visible < D ? visible : D;
        if (read.count || lanes != read.available) {
            if constexpr (D == 1) {
                read.data = lanes ? mem[head] : T{};
            } else {
                for (unsigned i = 0; i < lanes; ++i) read.data[i] = mem[advance(head,i)];
                for (unsigned i = lanes; i < read.available; ++i) read.data[i] = T{};
            }
            read.available = lanes;
        }
    }
public:
    Queue() { write.available = Depth < E ? Depth : E; }
    Enq<T,E> writer() { return Enq<T,E>(write); }
    Deq<T,D> reader() { return Deq<T,D>(read); }
    void reset() {
        write = {};
        read = {};
        sync = {};
        head = tail = size = 0;
        write.available = Depth < E ? Depth : E;
    }
    void commit(bool w = true, bool r = true) {
        if constexpr (!CDC) {
            if (!write.count && !read.count) {
#ifndef NDEBUG
                write.called = false; // a zero-lane call still reserved the port
#endif
                return;
            }
            if constexpr (Depth <= 2 && E == 1 && D == 1) {
                // A one- or two-slot channel is a register plus a skid slot.
                if (read.count) {
                    if constexpr (Depth == 2) {
                        if (size == 2) read.data = mem[0];
                    }
                    --size;
                }
                if (write.count) {
                    if (size == 0) read.data = write.data;
                    else mem[0] = write.data;
                    ++size;
                }
                read.available = size != 0;
                write.available = size < Depth;
                write.count = read.count = 0;
                write.called = read.called = false;
                return;
            }
        } else {
            assert((w || !write.called) && (r || !read.called));
        }
        const unsigned pushed = write.count, popped = read.count;
        if constexpr (E == 1) {
            if (pushed) mem[tail] = write.data;
        } else {
            for (unsigned i = 0; i < pushed; ++i) mem[advance(tail,i)] = write.data[i];
        }
        tail = advance(tail,pushed);
        head = advance(head,popped);
        if constexpr (CDC) {
            const auto free = w ? Depth - (sync.written + pushed - sync.sampled_taken) : write.available;
            const auto visible = r ? sync.sampled_written - (sync.taken + popped) : read.available;
            if (w) sync.sampled_taken = sync.taken;
            if (r) sync.sampled_written = sync.written;
            sync.written += pushed;
            sync.taken += popped;
            publish(free, visible);
        } else {
            size = size + pushed - popped;
            publish(Depth - size, size);
        }
        write.called = read.called = false;
        write.count = read.count = 0;
    }
};
} // namespace vulasync
