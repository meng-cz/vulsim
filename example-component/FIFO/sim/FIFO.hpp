#pragma once

#include <array>
#include <cstddef>

// Fixed storage and a single staged input. No allocation on the cycle path.
template<class Spec>
class FifoModel {
    using T = typename Spec::T;
    using Count = typename Spec::Count;
    static constexpr auto depth = Spec::DEPTH;
    static constexpr bool bypass = Spec::MODE == Spec::FALL_THROUGH;
    std::array<T, depth> words{};
    T incoming{};
    std::size_t head = 0, tail = 0, used = 0;
    bool wants_push = false, wants_pop = false;
    bool clearing = false, joint = false, push = false, pop = false;

    static std::size_t advance(std::size_t index) {
        return index + 1 == depth ? 0 : index + 1;
    }

public:
    void reset() {
        head = tail = used = 0;
        clearing = joint = push = pop = false;
    }
    void flush() { clearing = true; }
    Count count() const { return Count(used); }

    bool enq_ready(const T &) const { return !clearing && !joint && used < depth; }
    bool deq_ready() const { return !clearing && !joint && (used || (bypass && push)); }
    void enq(const T &data) {
        push = true;
        incoming = data;
    }
    void deq(T &data) {
        pop = true;
        data = used ? words[head] : incoming;
    }
    void collect(bool in_valid, const T &data, bool out_valid) {
        joint = true;
        wants_push = in_valid;
        wants_pop = out_valid;
        if (in_valid) incoming = data;
    }
    void decide(bool &in_ready, bool &out_ready, T &item) {
        out_ready = !clearing && (used || (bypass && wants_push));
        pop = wants_pop && out_ready;
        in_ready = !clearing && (used < depth || pop);
        push = wants_push && in_ready;
        if (pop) item = used ? words[head] : incoming;
    }
    void commit() {
        if (clearing) {
            reset();
            return;
        }
        if (!(pop && push && !used)) {
            if (pop) {
                head = advance(head);
                --used;
            }
            if (push) {
                words[tail] = incoming;
                tail = advance(tail);
                ++used;
            }
        }
        joint = push = pop = false;
    }
};
