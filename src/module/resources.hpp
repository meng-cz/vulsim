// Copyright (c) 2025 Meng Chengzhen, in Shandong University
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

#include "common.hpp"
#include "bundlelib.h"
#include <map>
#include <memory>

// Byte ranges refer to the normalized pipeline body, before either lowering.
struct VulPipelineCall {
    string name, coordinates;
    vector<uint32_t> slots; // Empty in a discarded if constexpr branch.
    uint32_t begin, args_begin, end; // Offsets in the original body, after ( and ) respectively.
    VulDebugLoc location;
};

struct VulStaticPipeline {
    string name;
    int latency = 1;
    bool decomp = false;
    map<string, int> requests; // Module REQUEST name -> one-based call stage.
    vector<VulPipelineCall> calls; // Closing parenthesis order, so arguments precede their caller.
    vector<uint32_t> returns; // Only returns from this pipeline, excluding lambdas.
    VulDebugLoc declaration_loc;
    vector<string> endpoints, codelines;
    VulDebugLocs codelines_debug;
};

struct VulStaticRegister {
    VulRegisterRole role = VulRegisterRole::Ordinary;
    VulDebugLoc declaration_loc;
    BMemberName name;
    VulStaticTypeSignature signature;
    vector<ConfigRealValue> dims; // only for array types
    ConfigRealValue ports;
    vector<string> reset_codelines;
    VulDebugLocs reset_codelines_debug;
    string trace_path; // Logical pipeline path, independent of generated storage names.
};

struct VulStaticWire {
    BMemberName name;
    VulStaticTypeSignature signature;
    vector<string> reset_codelines;
    VulDebugLocs reset_codelines_debug;
};

struct VulStaticBRAM {
    InstanceName name;
    VulStaticTypeSignature data_type;
    ConfigRealValue addr_size;
    ConfigRealValue addr_width;
    ConfigRealValue read_ports;
    ConfigRealValue write_ports;
};

struct VulResource {
    string provider, slot, source, output, bytes, digest;
    bool executable = false;
};

struct VulStaticDigitalROM {
    InstanceName name;
    ConfigRealValue data_width;
    ConfigRealValue addr_size;
    ConfigRealValue addr_width;
    ConfigRealValue read_ports;
    string init_path, slot;
    bool discover = false;
    std::shared_ptr<const VulResource> resource;
};

struct VulStaticKeyed {
    string name, hash_expr;
    VulStaticTypeSignature key, value, hash;
    bool has_value, custom_hash, write_first;
    uint32_t read_ports, write_ports;
    uint32_t key_width = 0, value_width = 0, hash_width = 0;
    vector<FlatField> key_fields, value_fields;
};

struct VulStaticPriorityQueue : VulStaticKeyed {
    uint32_t depth, priority_bits;
    bool min_first;
    bool storeKey() const;
};

struct VulStaticIDPool {
    string name;
    uint32_t size, alloc_ports, free_ports;
    bool round_robin, free_first;
};

struct VulStaticLinkedList {
    string name;
    VulStaticTypeSignature type;
    uint32_t depth, head_reads, tail_reads, head_writes, tail_writes;
    bool head_write_first, tail_write_first, tail_first;
    uint32_t width = 0;
    vector<FlatField> fields;
};

struct VulStaticMap : VulStaticKeyed {
    bool sync;
    enum Policy { FIFO = 0, LRU = 1, MRU = 2 } policy;
    uint32_t ways, sets;
};

struct VulStaticQueue {
    InstanceName name;
    VulStaticTypeSignature type;
    ConfigRealValue depth;
    ConfigRealValue enq_width;
    ConfigRealValue deq_width;
};

// A port either terminates at a local caller or passes through to one child.
// A nonempty queue names a local alias, which has no external pins.
struct VulAsyncPort {
    bool enq = false;
    VulStaticTypeSignature type{};
    uint32_t width = 0;
    string queue;
    bool forwarded = false;
    uint32_t caller_clock = 0;
};

struct VulAsyncRoute {
    string child, port;
    string target;  // local queue or outward-facing port
    bool queue;
    bool enq = false;
    vulir::SourceRef source;
    bool childOnLeft = true;
};
