// Copyright (c) 2026 Meng Chengzhen, in Shandong University
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <coroutine>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace vulpipeline {

// Each activation owns its frame, including all inputs and local variables.
struct Task {
    struct promise_type;
    using Handle = std::coroutine_handle<promise_type>;
    struct promise_type {
        int stage = 1;
        int delay = 0;
        std::exception_ptr error;
        Task get_return_object() { return Task(Handle::from_promise(*this)); }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { error = std::current_exception(); }
    };
    Handle handle;
    explicit Task(Handle h) : handle(h) {}
    Task(Task &&other) noexcept : handle(std::exchange(other.handle, {})) {}
    ~Task() { if (handle) handle.destroy(); }
};

// The call runs on wakeup. Equal-stage checkpoints continue synchronously.
template<class F>
struct Checkpoint {
    int stage;
    const char *name;
    F invoke;
    bool await_ready() const noexcept { return false; }
    bool await_suspend(Task::Handle handle) const {
        auto &p = handle.promise();
        if (stage < p.stage)
            throw std::logic_error(std::string("PIPELINE stage order violation at ") + name +
                                   ": " + std::to_string(p.stage) + " -> " + std::to_string(stage));
        p.delay = stage - p.stage;
        p.stage = stage;
        return p.delay != 0;
    }
    decltype(auto) await_resume() { return invoke(); }
};

// Clang 14 lacks aggregate template argument deduction for this awaiter.
template<class F>
Checkpoint(int, const char *, F) -> Checkpoint<F>;

// One clock per simulation. Dispatch in module update order, so a resumed
// request observes the same transaction ordering as an ordinary tick.
class Scheduler {
    // Every suspension lasts 1..max_latency-1 cycles. A resumed task can
    // never append to the bucket being visited. Retain capacity across laps.
    struct Bucket {
        std::vector<std::vector<Task>> tasks;
        std::size_t pending = 0;
    };
    std::vector<Bucket> wheel;
    std::size_t cursor = 0, owner_count = 0;
public:
    // Each generated scope lives with one simulation. Assign an index
    // lazily on its first suspension, and keep it across resets.
    struct Owner {
        std::size_t index = static_cast<std::size_t>(-1);
    };
    explicit Scheduler(std::size_t max_latency) : wheel(max_latency) {
        if (!max_latency) throw std::invalid_argument("Empty PIPELINE scheduler");
    }
    void resume(Owner &owner, Task task) {
        auto h = task.handle;
        h.resume();
        const auto &p = h.promise();
        if (p.error) std::rethrow_exception(p.error);
        if (h.done()) return;
        if (p.delay <= 0 || std::size_t(p.delay) >= wheel.size())
            throw std::logic_error("Invalid PIPELINE wakeup delay");
        std::size_t slot = cursor + p.delay;
        if (slot >= wheel.size()) slot -= wheel.size();
        auto &bucket = wheel[slot];
        if (owner.index == static_cast<std::size_t>(-1)) owner.index = owner_count++;
        if (owner.index >= bucket.tasks.size()) bucket.tasks.resize(owner.index + 1);
        bucket.tasks[owner.index].push_back(std::move(task));
        ++bucket.pending;
    }
    void wake(Owner &owner) {
        auto &bucket = wheel[cursor];
        if (!bucket.pending || owner.index >= bucket.tasks.size()) return;
        auto &tasks = bucket.tasks[owner.index];
        if (tasks.empty()) return;
        bucket.pending -= tasks.size();
        for (auto &task : tasks) resume(owner, std::move(task));
        tasks.clear();
    }
    void advance() {
        if (wheel[cursor].pending) throw std::logic_error("Missed PIPELINE wakeup");
        if (++cursor == wheel.size()) cursor = 0;
    }
    void reset() {
        for (auto &bucket : wheel) {
            bucket.tasks.clear();
            bucket.pending = 0;
        }
        cursor = 0;
    }
};

} // namespace vulpipeline
