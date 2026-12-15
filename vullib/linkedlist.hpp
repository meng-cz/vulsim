#pragma once

#include <array>
#include <cassert>
#include <cstdint>

// Fixed node pool. Unused nodes share their next link with the free list.
template<class T, uint32_t Depth, uint32_t HeadReads = 1, uint32_t TailReads = 1,
         uint32_t HeadWrites = 1, uint32_t TailWrites = 1, bool HeadWriteFirst = false,
         bool TailWriteFirst = false, bool TailFirst = false>
class VulLinkedList {
    static_assert(Depth && (HeadReads || TailReads) && (HeadWrites || TailWrites));
    struct Node {
        T value{};
        uint32_t prev = 0, next = 0;
    };
    enum class ReadOp { Idle, Peek, Pop };
    struct ReadPort {
        ReadOp op = ReadOp::Idle;
        bool valid = false;
        T value{};
        void request(ReadOp action) {
            assert(op == ReadOp::Idle);
            op = action;
        }
    };
    struct WritePort {
        bool pending = false, accepted = false;
        T value{};
        void request(const T &data) {
            assert(!pending);
            pending = true;
            value = data;
        }
    };
    std::array<Node, Depth> nodes{};
    std::array<ReadPort, HeadReads> head_r{};
    std::array<ReadPort, TailReads> tail_r{};
    std::array<WritePort, HeadWrites> head_w{};
    std::array<WritePort, TailWrites> tail_w{};
    uint32_t head = 0, tail = 0, free_head = 0, count = 0;
    bool clear = false;

    void readEnd(auto &ports, bool back) {
        for (auto &r : ports) {
            r.valid = r.op != ReadOp::Idle && !empty();
            const auto slot = back ? tail : head;
            r.value = r.valid ? nodes[slot].value : T{};
            if (r.valid && r.op == ReadOp::Pop) {
                if (--count == 0) head = tail = 0;
                else if (back) tail = nodes[slot].prev;
                else head = nodes[slot].next;
                nodes[slot].next = free_head;
                free_head = slot;
            }
            r.op = ReadOp::Idle;
        }
    }
    void writeEnd(auto &ports, bool back) {
        for (auto &w : ports) {
            w.accepted = w.pending && !full();
            w.pending = false;
            if (!w.accepted) continue;
            const auto slot = free_head;
            free_head = nodes[slot].next;
            nodes[slot].value = w.value;
            if (empty()) head = tail = slot;
            else if (back) {
                nodes[tail].next = slot;
                nodes[slot].prev = tail;
                tail = slot;
            } else {
                nodes[head].prev = slot;
                nodes[slot].next = head;
                head = slot;
            }
            ++count;
        }
    }
    void reads(bool after_writes) {
        if (TailFirst && TailWriteFirst == after_writes) readEnd(tail_r, true);
        if (HeadWriteFirst == after_writes) readEnd(head_r, false);
        if (!TailFirst && TailWriteFirst == after_writes) readEnd(tail_r, true);
    }

public:
    VulLinkedList() { reset(); }
    void reset() {
        head = tail = free_head = count = 0;
        for (uint32_t i = 0; i < Depth; ++i) nodes[i].next = i + 1;
        head_r = {};
        tail_r = {};
        head_w = {};
        tail_w = {};
        clear = false;
    }
    uint32_t size() const { return count; }
    bool empty() const { return count == 0; }
    bool full() const { return count == Depth; }
    void clrnext() { clear = true; }

    template<unsigned P = 0> requires (P < HeadReads)
    void peek_head_next() { head_r[P].request(ReadOp::Peek); }
    template<unsigned P = 0> requires (P < HeadReads)
    void pop_head_next() { head_r[P].request(ReadOp::Pop); }
    template<unsigned P = 0> requires (P < HeadReads)
    bool head_valid() const { return head_r[P].valid; }
    template<unsigned P = 0> requires (P < HeadReads)
    T head_value() const { return head_r[P].value; }
    template<unsigned P = 0> requires (P < HeadWrites)
    void push_head_next(const T &value) { head_w[P].request(value); }
    template<unsigned P = 0> requires (P < HeadWrites)
    bool head_accepted() const { return head_w[P].accepted; }

    template<unsigned P = 0> requires (P < TailReads)
    void peek_tail_next() { tail_r[P].request(ReadOp::Peek); }
    template<unsigned P = 0> requires (P < TailReads)
    void pop_tail_next() { tail_r[P].request(ReadOp::Pop); }
    template<unsigned P = 0> requires (P < TailReads)
    bool tail_valid() const { return tail_r[P].valid; }
    template<unsigned P = 0> requires (P < TailReads)
    T tail_value() const { return tail_r[P].value; }
    template<unsigned P = 0> requires (P < TailWrites)
    void push_tail_next(const T &value) { tail_w[P].request(value); }
    template<unsigned P = 0> requires (P < TailWrites)
    bool tail_accepted() const { return tail_w[P].accepted; }

    void apply_next_tick() {
        if (clear) { reset(); return; }
        reads(false);
        if (TailFirst) writeEnd(tail_w, true);
        writeEnd(head_w, false);
        if (!TailFirst) writeEnd(tail_w, true);
        reads(true);
    }
};
