#include "runtime/pipeline.hpp"

#include <cassert>
#include <iostream>
#include <vector>

using namespace vulpipeline;

namespace {
Task request(std::vector<int>& events, int id) {
    // Two calls in the same stage must finish in one wakeup.
    const int value = co_await Checkpoint{2, "read", [&] {
        events.push_back(id);
        return id * 10;
    }};
    co_await Checkpoint{2, "forward", [&] { events.push_back(value); }};
    co_await Checkpoint{4, "write", [&] { events.push_back(value + 1); }};
}

Task backwards() {
    co_await Checkpoint{2, "first", [] {}};
    co_await Checkpoint{1, "second", [] {}};
}
} // namespace

int main() {
    Scheduler scheduler(4);
    Scheduler::Owner a, b;
    std::vector<int> events;
    scheduler.resume(a, request(events, 1));
    scheduler.resume(b, request(events, 2));
    scheduler.resume(a, request(events, 3));
    assert(events.empty());
    scheduler.advance();
    scheduler.wake(b);
    scheduler.wake(a);
    assert((events == std::vector<int>{2, 20, 1, 10, 3, 30}));
    scheduler.advance();
    scheduler.wake(a);
    scheduler.wake(b);
    assert(events.size() == 6);
    scheduler.advance();
    scheduler.wake(a);
    scheduler.wake(b);
    assert((events == std::vector<int>{2, 20, 1, 10, 3, 30, 11, 31, 21}));

    scheduler.resume(a, request(events, 4)); // wraps to the first slot
    scheduler.advance();
    scheduler.wake(a);
    assert(events.size() == 11 && events.back() == 40);
    scheduler.reset();
    events.clear();
    scheduler.resume(b, request(events, 5));
    for (int i = 0; i < 4; ++i) {
        scheduler.advance();
        scheduler.wake(a);
        scheduler.wake(b);
    }
    assert((events == std::vector<int>{5, 50, 51}));

    scheduler.resume(a, backwards());
    scheduler.advance();
    try {
        scheduler.wake(a);
        assert(false && "accepted a backwards checkpoint");
    } catch (const std::logic_error& e) {
        assert(std::string(e.what()).find("stage order violation") != std::string::npos);
    }
    std::cout << "PASS pipeline wake order, stage timing, reset and error propagation\n";
}
