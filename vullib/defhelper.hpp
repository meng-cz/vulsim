// MIT License

// Copyright (c) 2025 Meng Chengzhen, in Shandong University

// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:

// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.

// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#ifndef PROJECT
#define PROJECT(path)
#endif

/**
 * The contents of this header file are only used to assist in syntax checking
 * and code completion during coding, and have no connection to the final
 * runtime semantics.
 */

#include <inttypes.h>
#include <fixint.hpp>
#include <vul_test.hpp>
#include <memory/ram.hpp>
#include <memory/storage.hpp>
#include <queues/queue.hpp>

#include <array>

inline constexpr int64_t clog2(int64_t value) {
    if (value <= 1) return 0;
    int64_t result = 0;
    int64_t threshold = 1;
    while (threshold < value) {
        threshold <<= 1;
        ++result;
    }
    return result;
}

// Editor declarations cover the positional scalar subset. Named declarations
// and bracketed dimension lists are checked by vul, not by the C++ preprocessor.
// No definitions here participate in simulation or RTL generation.
#include <type_traits>

#define HELPER() inline namespace helper
#define CONFIG(name, value) constexpr int64_t name = value;
#define PARAMETER(name, value) constexpr int64_t name = value;
// Editor declarations only. The VUL front end performs actual type and
// constant binding at the call site, including TYPEOF and VALUEOF.
#define BOOL_PARAMETER(name, value) constexpr bool name = value;
#define TYPE_PARAMETER(name, ...) using name = VUL_IDE_FIRST(__VA_OPT__(__VA_ARGS__,) uint32_t);
// A Main selection names a candidate that only exists in the DUT. Use
// a placeholder in that case; the module declaration supplies the list.
#define OPTION_PARAMETER(name, default_value, ...) \
    __VA_OPT__(enum { __VA_ARGS__ };) \
    constexpr auto name = VUL_IDE_FIRST(__VA_OPT__(default_value,) 0);
#define DERIVED(name, value) constexpr auto name = value;
#define EXPORT_VALUE(name, value) constexpr auto name = value;
#define EXPORT_TYPE(name, type) using name = type;
#define MODULE_ALIAS(...)
#define TYPEOF(instance, name) uint32_t
#define VALUEOF(instance, name) 1
#define REQUIRE(expr, message)
#define WHEN(expr) inline namespace VUL_IDE_CAT(vul_when_, __LINE__)
#define bitwidth(type) 1
#define ALIAS(name, type) using name = type;
#define STRUCT(name) struct name
#define ENUM(name) enum class name

// Scalar REGISTER supports an optional positional write-port count and an
// optional reset body. The trailing function declaration accepts either ';'
// or '{ ... }', keeping the reset object in its original element type.
#define VUL_IDE_REGISTER_SELECT(_1, _2, _3, macro, ...) macro
#define VUL_IDE_REGISTER_2(name, type) VUL_IDE_REGISTER_3(name, type, 1)
#define VUL_IDE_REGISTER_3(name, type, ports) \
    VulRegister<type, ports> name; void __##name##_reset(type& name)
#define REGISTER(...) \
    VUL_IDE_REGISTER_SELECT(__VA_ARGS__, VUL_IDE_REGISTER_3, VUL_IDE_REGISTER_2)(__VA_ARGS__)
#define WIRE(name, type) type name; void __##name##_reset(type& name)

// Explicit pipelines. Expose positional endpoints to queries and model
// STATE reset blocks with a scoped value. The VUL binder resolves forward
// references to outgoing PIPEVARs, which a C++ namespace cannot provide.
struct VulIDEStage {
    bool isstalled() const;
    void stall();
    void flush();
};
struct VulIDEStagedPipeline {
    bool can_push() const;
    template<class... Args> void pushnext(const Args &...);
    void stall();
    void flush();
};
#define IREG(name, type, ...) type name; void __vul_reset_##name(type &name)
#define OREG(name, type) type name
#define OVALID(name) bool name
#define VUL_IDE_SP_EXPAND(...) __VA_ARGS__
#define VUL_IDE_SP_AGAIN() VUL_IDE_SP_FIELDS
#define VUL_IDE_SP_FIELDS(first, ...) first; __VA_OPT__(VUL_IDE_SP_AGAIN VUL_IDE_SP_EMPTY()() (__VA_ARGS__))
#define VUL_IDE_SP_EMPTY()
#define VUL_IDE_SP_REPEAT(...) VUL_IDE_SP_EXPAND(VUL_IDE_SP_EXPAND(VUL_IDE_SP_EXPAND(__VA_ARGS__)))
#define STAGED_PIPELINE(name, ...) VulIDEStagedPipeline name; \
    __VA_OPT__(VUL_IDE_SP_REPEAT(VUL_IDE_SP_REPEAT(VUL_IDE_SP_REPEAT(VUL_IDE_SP_FIELDS(__VA_ARGS__))))) \
    namespace __vul_stages_##name
#define STAGE(name) VulIDEStage name; void __vul_stage_##name()
#define PIPEVAR(name, type) type name
#define STATE(name, type) VulRegister<type, 1> name; if (type name{}; true)

#define ARG(type) const type &
#define RESP(type) type &

// Detect a positional handshake literal before the ARG/RESP sequence. Omitted
// handshake keeps REQUEST(name, ARG(T) x) usable without an extra API name.
#define VUL_IDE_CAT_IMPL(a, b) a##b
#define VUL_IDE_CAT(a, b) VUL_IDE_CAT_IMPL(a, b)
#define VUL_IDE_FIRST(first, ...) first
#define VUL_IDE_SECOND(first, second, ...) second
#define VUL_IDE_PROBE(...) VUL_IDE_SECOND(__VA_ARGS__, 0)
#define VUL_IDE_HS_0 ~, 1
#define VUL_IDE_HS_1 ~, 1
#define VUL_IDE_HS_false ~, 1
#define VUL_IDE_HS_true ~, 1
#define VUL_IDE_IS_HS(first) VUL_IDE_PROBE(VUL_IDE_CAT(VUL_IDE_HS_, first))
#define VUL_IDE_REQUEST_0(name, ...) template<uint32_t... IDX> void name(__VA_ARGS__);
#define VUL_IDE_REQUEST_1(name, handshake, ...) \
    template<uint32_t... IDX> std::conditional_t<(handshake), bool, void> name(__VA_ARGS__);
#define REQUEST(name, ...) \
    VUL_IDE_CAT(VUL_IDE_REQUEST_, VUL_IDE_IS_HS(VUL_IDE_FIRST(__VA_ARGS__)))(name __VA_OPT__(,) __VA_ARGS__)
#define VUL_IDE_SERVICE_0(name, ...) template<uint32_t IDX = 0> void __##name(__VA_ARGS__)
#define VUL_IDE_SERVICE_1(name, handshake, ...) VUL_IDE_SERVICE_0(name, __VA_ARGS__)
#define SERVICE(name, ...) \
    VUL_IDE_CAT(VUL_IDE_SERVICE_, VUL_IDE_IS_HS(VUL_IDE_FIRST(__VA_ARGS__)))(name __VA_OPT__(,) __VA_ARGS__)
#define QUERY(name, type, ...) type name()
// Signatures and argument names in inherited bodies are resolved by VUL.
// Keep these definitions distinct from the editor's forward declarations.
#define SERVICE_IMPL(name, ...) template<uint32_t IDX = 0> void __vul_impl_##name()
#define QUERY_IMPL(name) auto __vul_impl_##name()
#define TICK_IMPL() void tick()

// Child aliases are supplied with their declared business signature for editor
// completion. Their actual handshake/type compatibility is checked by vul.
// The generator infers endpoint types from the binding, including across
// forwarding layers. Give the editor the methods even for an inferred type.
struct VulIDEAsyncEnq {
    uint8_t ready() const;
    template<class T, class Count = uint8_t> void enq(const T &, Count = 1);
};
struct VulIDEAsyncDeq {
    uint8_t valid() const;
    struct Value {
        template<class T> operator T() const;
        Value operator[](size_t) const;
    };
    Value deq();
};
#define ASYNCQUEUE(...)
#define ASYNCENQ(name, ...) VulIDEAsyncEnq name
#define ASYNCDEQ(name, ...) VulIDEAsyncDeq name
#define CONNECT_ASYNCQUEUE(...)
#define CHILD_INSTANCE(module, name, ...) void* name = nullptr;
#define USE_CHILD_SERVICE(instance, service, alias, ...) template<uint32_t... IDX> bool alias(__VA_ARGS__);
#define USE_CHILD_QUERY(instance, query, alias, type) type alias();
#define CONNECT_CR_CS(srcchild, srcreq, dstchild, dstserv)
#define CONNECT_CR_S(srcchild, srcreq, dstserv)
#define CONNECT_CR_R(srcchild, srcreq, dstreq)
#define CONNECT_S_CS(srcserv, dstchild, dstserv)

#define VUL_IDE_BRAM_SELECT(_1, _2, _3, _4, _5, _6, macro, ...) macro
#define VUL_IDE_BRAM_3(name, type, size) VUL_IDE_BRAM_5(name, type, size, 1, 1)
#define VUL_IDE_BRAM_4(name, type, size, read_ports) VUL_IDE_BRAM_5(name, type, size, read_ports, 1)
#define VUL_IDE_BRAM_5(name, type, size, read_ports, write_ports) \
    VulBRAM<type, size, read_ports, write_ports> name;
#define VUL_IDE_BRAM_6(name, type, size, read_ports, write_ports, mode) \
    std::conditional_t<(#mode[0] == '1'), VulBRAM1RW<type, size>, VulBRAM<type, size, read_ports, write_ports>> name;
#define BRAM(...) \
    VUL_IDE_BRAM_SELECT(__VA_ARGS__, VUL_IDE_BRAM_6, VUL_IDE_BRAM_5, VUL_IDE_BRAM_4, VUL_IDE_BRAM_3)(__VA_ARGS__)
#define ROM(name, data_width, size, read_ports, init) VulROM<data_width, size, read_ports> name(init);
template<class K, class V, bool HasValue>
struct VulIDEPriorityQueue {
    uint32_t size() const;
    bool empty() const;
    bool full() const;
    void clrnext();
    template<unsigned P = 0> void peeknext();
    template<unsigned P = 0> void popnext();
    template<unsigned P = 0> bool valid() const;
    template<unsigned P = 0> K key() const;
    template<unsigned P = 0> V value() const requires HasValue;
    template<unsigned P = 0> void pushnext(const K &) requires (!HasValue);
    template<unsigned P = 0> void pushnext(const K &, const V &) requires HasValue;
    template<unsigned P = 0> bool accepted() const;
};
#define PRIORITYQUEUE(name, key, depth, ...) VulIDEPriorityQueue<key, bool, false> name;
#define PRIORITYMAP(name, key, value, depth, ...) VulIDEPriorityQueue<key, value, true> name;

struct VulIDEIDPool {
    uint32_t available() const;
    void clrnext();
    template<unsigned P = 0> void allocnext();
    template<unsigned P = 0> bool allocated() const;
    template<unsigned P = 0> uint32_t id() const;
    template<unsigned P = 0> void freenext(uint32_t);
    template<unsigned P = 0> bool freed() const;
};
#define IDPOOL(name, size, ...) VulIDEIDPool name;

template<class T>
struct VulIDELinkedList {
    uint32_t size() const;
    bool empty() const;
    bool full() const;
    void clrnext();
    template<unsigned P = 0> void peek_head_next();
    template<unsigned P = 0> void pop_head_next();
    template<unsigned P = 0> bool head_valid() const;
    template<unsigned P = 0> T head_value() const;
    template<unsigned P = 0> void push_head_next(const T &);
    template<unsigned P = 0> bool head_accepted() const;
    template<unsigned P = 0> void peek_tail_next();
    template<unsigned P = 0> void pop_tail_next();
    template<unsigned P = 0> bool tail_valid() const;
    template<unsigned P = 0> T tail_value() const;
    template<unsigned P = 0> void push_tail_next(const T &);
    template<unsigned P = 0> bool tail_accepted() const;
};
#define LINKEDLIST(name, type, depth, ...) VulIDELinkedList<type> name;

template<class K, class V, bool Sync, bool HasValue>
struct VulIDEMap {
    template<unsigned P = 0> bool read(const K &) requires (!Sync);
    template<unsigned P = 0> void readnext(const K &) requires Sync;
    template<unsigned P = 0> bool hit() const requires Sync;
    template<unsigned P = 0> V value() const requires HasValue;
    template<unsigned P = 0> void writenext(const K &) requires (!HasValue);
    template<unsigned P = 0> void writenext(const K &, const V &) requires HasValue;
    template<unsigned P = 0> void erasenext(const K &);
    template<unsigned P = 0> void clrnext();
};
#define SET(name, key, ...) VulIDEMap<key, bool, false, false> name;
#define MAP(name, key, value, ...) VulIDEMap<key, value, false, true> name;
#define SYNCSET(name, key, ...) VulIDEMap<key, bool, true, false> name;
#define SYNCMAP(name, key, value, ...) VulIDEMap<key, value, true, true> name;

#define VUL_IDE_QUEUE_SELECT(_1, _2, _3, _4, _5, macro, ...) macro
#define VUL_IDE_QUEUE_3(name, type, depth) VulQueue<type, depth> name;
#define VUL_IDE_QUEUE_4(name, type, depth, enq_width) VUL_IDE_QUEUE_5(name, type, depth, enq_width, 1)
#define VUL_IDE_QUEUE_5(name, type, depth, enq_width, deq_width) \
    std::conditional_t<(enq_width == 1 && deq_width == 1), VulQueue<type, depth>, VulQueueMP<type, depth, enq_width, deq_width>> name;
#define QUEUE(...) \
    VUL_IDE_QUEUE_SELECT(__VA_ARGS__, VUL_IDE_QUEUE_5, VUL_IDE_QUEUE_4, VUL_IDE_QUEUE_3)(__VA_ARGS__)

// Version scopes intentionally contain no editor-side implementation selection.
#define INTERFACE() inline namespace vul_interface
#define VERSION(name) namespace name
#define USE_VERSION(name) namespace name {} using namespace name;
