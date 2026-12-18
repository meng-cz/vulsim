// Exercise native SV and standalone C++ models on exactly the same requests.
#include "VComponents.h"
#include "vullib.h"
#include "queues/asyncqueue.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <random>

namespace {
constexpr unsigned Seed = 0x564c4942;
std::mt19937 rng(Seed);
unsigned cycle;

void check(const char *signal, unsigned actual, unsigned expected, unsigned port = 0) {
    if (actual == expected) return;
    std::cerr << "seed=" << Seed << " cycle=" << cycle << " " << signal << "[" << port
              << "] expected=" << expected << " actual=" << actual << '\n';
    std::exit(1);
}

struct Hash {
    static constexpr unsigned width = 3;
    static unsigned hash(uint8_t key) { return key & 7; }
    static bool equal(uint8_t a, uint8_t b) { return a == b; }
};

struct Models {
    VulIDPool<7, 2, 2, true> pool;
    VulLinkedList<uint8_t, 5, 1, 1, 1, 1, true, false, true> list;
    VulPriorityQueue<uint8_t, uint8_t, Hash, true, 5, 2, 2, 2, true> pq;
    VulMap<uint8_t, uint8_t, Hash, 3, 2, 1, true, true, true, 2, 2> map;
    VulQueue<uint8_t, 3> fifo;
    VulQueueMP<uint8_t, 5, 3, 2> batch;
    vulasync::Queue<uint8_t, 5, 3, 2> related;
    vulasync::Queue<uint8_t, 5, 3, 2, true> crossing;
    std::deque<uint8_t> related_order, crossing_order;
    VulBRAM<uint8_t, 8, 2, 2> ram;
    VulBRAM1RW<uint8_t, 8> single;
    VulROM<8, 8, 2> rom{"rom.hex"};

    template<unsigned P>
    void drive_port(VComponents &d) {
        // Initialize all locations before reading RAM. Force regular address,
        // key and ID collisions in addition to those from the random stream.
        d.ren[P] = cycle > 8 && (rng() & 1);
        d.pop[P] = rng() % 4 != 0;
        d.wen[P] = cycle <= 8 || (rng() & 1);
        d.keys[P] = P && cycle % 5 == 0 ? d.keys[0] : rng() % 32;
        d.lookup_key[P] = cycle % 3 ? rng() % 32 : d.keys[P];
        d.release_id[P] = P && cycle % 4 == 0 ? d.release_id[0] : rng() % 10;
        d.data[P] = rng();
        if (cycle <= 8) d.write_addr[P] = cycle - 1;
        else d.write_addr[P] = P && cycle % 3 == 0 ? d.write_addr[0] : rng() % 8;
        d.read_addr[P] = cycle % 3 ? rng() % 8 : d.write_addr[P];
        d.erase[P] = !d.wen[P] && rng() % 4 == 0;
        d.map_clear[P] = rng() % 127 == 0;
        if (d.ren[P]) {
            pool.allocnext<P>();
            if constexpr (P == 0) {
                if (d.pop[P]) list.pop_head_next(); else list.peek_head_next();
            } else {
                if (d.pop[P]) list.pop_tail_next(); else list.peek_tail_next();
            }
            if (d.pop[P]) pq.popnext<P>(); else pq.peeknext<P>();
            map.readnext<P>(d.lookup_key[P]);
            ram.readreq<P>(Int<3>(d.read_addr[P]));
            rom.readreq<P>(Int<3>(d.read_addr[P]));
        }
        if (d.wen[P]) {
            pool.freenext<P>(d.release_id[P]);
            if constexpr (P == 0) list.push_head_next(d.data[P]);
            else list.push_tail_next(d.data[P]);
            pq.pushnext<P>(d.keys[P], d.data[P]);
            ram.write<P>(Int<3>(d.write_addr[P]), d.data[P]);
        }
        if (d.map_clear[P]) map.clrnext<P>();
        else if (d.wen[P]) map.writenext<P>(d.keys[P], d.data[P]);
        else if (d.erase[P]) map.erasenext<P>(d.keys[P]);
    }

    template<unsigned P>
    void check_port(const VComponents &d) const {
        check("pool.granted", d.granted[P], pool.allocated<P>(), P);
        check("pool.id", d.ids[P], pool.id<P>(), P);
        check("pool.freed", d.freed[P], pool.freed<P>(), P);
        check("list.accepted", d.list_accepted[P], P ? list.tail_accepted() : list.head_accepted(), P);
        check("list.valid", d.list_valid[P], P ? list.tail_valid() : list.head_valid(), P);
        check("list.data", d.list_data[P], P ? list.tail_value() : list.head_value(), P);
        check("priority.accepted", d.pq_accepted[P], pq.accepted<P>(), P);
        check("priority.valid", d.pq_valid[P], pq.valid<P>(), P);
        check("priority.key", d.pq_keys[P], pq.key<P>(), P);
        check("priority.value", d.pq_data[P], pq.value<P>(), P);
        check("map.hit", d.hit[P], map.hit<P>(), P);
        check("map.value", d.values_out[P], map.value<P>(), P);
        if (d.ren[P]) {
            check("ram.data", d.ram_data[P], ram.readdata<P>(), P);
            check("rom.data", d.rom_data[P], rom.readdata<P>().template to<unsigned>(), P);
        }
    }

    void step(VComponents &d) {
        drive_port<0>(d);
        drive_port<1>(d);
        if (d.ren[0] || d.wen[0])
            single.req(Int<3>(d.write_addr[0]), d.data[0], d.wen[0]);
        d.q_push = fifo.enqready() && (rng() & 1);
        d.q_pop = fifo.deqvalid() && (rng() & 1);
        if (d.q_push) fifo.enqnext(d.data[0]);
        if (d.q_pop) fifo.deqnext();
        d.mp_push = rng() % (batch.enqreqdy() + 1);
        d.mp_pop = rng() % (batch.deqvalid() + 1);
        std::array<uint8_t, 3> lanes;
        for (unsigned i = 0; i < 3; ++i) d.lanes[i] = lanes[i] = rng();
        batch.enqnext(lanes, d.mp_push);
        batch.deqnext(d.mp_pop);
        d.clear_all[0] = cycle % 113 == 0;
        if (d.clear_all[0]) {
            pool.clrnext();
            list.clrnext();
            pq.clrnext();
            fifo.clrnext();
            batch.clrnext();
        }
        pool.apply_next_tick();
        list.apply_next_tick();
        pq.apply_next_tick();
        map.apply_next_tick();
        fifo.apply_next_tick();
        batch.apply_next_tick();
        ram.apply_next_tick();
        single.apply_next_tick();
        rom.apply_next_tick();
    }

    void verify(const VComponents &d) const {
        check_port<0>(d);
        check_port<1>(d);
        check("pool.available", d.available[0], pool.available());
        check("list.count", d.list_count[0], list.size());
        check("priority.count", d.pq_count[0], pq.size());
        if (d.ren[0] && !d.wen[0]) check("single.data", d.single_data, single.readdata());
        check("fifo.ready", d.q_ready, fifo.enqready());
        check("fifo.valid", d.q_valid, fifo.deqvalid());
        if (fifo.deqvalid()) check("fifo.data", d.q_data, fifo.front());
        check("batch.ready", d.mp_ready, batch.enqreqdy());
        check("batch.valid", d.mp_valid, batch.deqvalid());
        for (unsigned i = 0; i < batch.deqvalid(); ++i)
            check("batch.data", d.mp_data[i], batch.front()[i], i);
    }
};

// Check the pre-edge snapshot. Simultaneous edges must not make a write or
// an acknowledgement visible to the other side in the same time slot.
template<bool CDC>
void transfer(vulasync::Queue<uint8_t, 5, 3, 2, CDC> &q, std::deque<uint8_t> &order,
              bool write, bool read, VComponents &d) {
    auto tx = q.writer();
    auto rx = q.reader();
    auto &mask = CDC ? d.cdc_mask : d.mask;
    auto &take = CDC ? d.cdc_take : d.take;
    const unsigned data = CDC ? d.cdc_data : d.stream_data;
    check(CDC ? "cdc.ready" : "async.ready", CDC ? d.cdc_ready : d.ready, tx.ready());
    check(CDC ? "cdc.valid" : "async.valid", CDC ? d.cdc_valid : d.stream_valid, rx.valid());

    // Independently track order and capacity, even when both models agree.
    const unsigned occupied = order.size();
    const unsigned readable = std::min(2u, occupied);
    const unsigned writable = std::min(3u, 5 - occupied);
    // Synchronization may delay a grant, but may never create extra capacity.
    if (!CDC || rx.valid() > readable)
        check(CDC ? "cdc.read_limit" : "async.readable", rx.valid(), readable);
    if (!CDC || tx.ready() > writable)
        check(CDC ? "cdc.write_limit" : "async.writable", tx.ready(), writable);
    for (unsigned i = 0; i < rx.valid(); ++i)
        check(CDC ? "cdc.order" : "async.order", (data >> (8 * i)) & 255, order[i], i);

    mask = write ? rng() % 8 : 0;
    if (std::popcount(mask) > tx.ready()) mask = 0;
    if (mask) {
        tx.enq({d.lanes[0], d.lanes[1], d.lanes[2]}, Int<3>(mask));
        for (unsigned i = 0; i < 3; ++i)
            if (mask & (1u << i)) order.push_back(d.lanes[i]);
    }
    take = read && rx.valid() && (rng() & 1);
    if (take) {
        auto words = rx.deq();
        check(CDC ? "cdc.data" : "async.data", data, words[0] | (unsigned(words[1]) << 8));
        for (unsigned i = 0; i < rx.valid(); ++i) order.pop_front();
    }
    q.commit(write, read);
}
} // namespace

int main() {
    VComponents d;
    Models models;
    unsigned since_reset = 0;
    for (cycle = 0; cycle < 20000; ++cycle) {
        d.clk = d.wclk = d.rclk = 0;
        d.rstn = cycle % 997 != 0;
        d.eval();
        const bool w = !d.rstn || (rng() % 3 != 0);
        const bool r = !d.rstn || (rng() % 2 != 0);
        if (!d.rstn) {
            since_reset = 0;
            // RAM contents survive reset. Cancel all in-flight queue operations.
            models.pool.reset();
            models.list.reset();
            models.pq.reset();
            models.map = {};
            models.fifo = {};
            models.batch = {};
            models.crossing.reset();
            models.related.reset();
            models.related_order.clear();
            models.crossing_order.clear();
            d.mask = d.take = d.cdc_mask = d.cdc_take = 0;
        } else {
            ++since_reset;
            models.step(d);
            transfer(models.related, models.related_order, true, true, d);
            transfer(models.crossing, models.crossing_order, w, r, d);
        }
        d.eval();
        const bool active = !d.rstn || since_reset % 3 == 1;
        check("divider.active", d.active, active);
        check("divider.low", d.divided, 0);
        d.clk = 1;
        d.wclk = w;
        d.rclk = r;
        d.eval();
        check("divider.high", d.divided, active);
        if (d.rstn) models.verify(d);
    }
    d.final();
    std::cout << "PASS 20000 cycles of C++/SV component comparisons, seed=" << Seed << '\n';
}
