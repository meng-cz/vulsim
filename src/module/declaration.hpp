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

#include "connections.hpp"
#include "schedule.hpp"
#include "transactions.hpp"
#include "staged.hpp"
#include "types/binding.hpp"
#include "vulir/model.hpp"
#include <map>
#include <memory>
#include <unordered_map>

struct VulTempPipeline {
    string name, latency, decomp = "0";
    map<string, string> requests;
    VulDebugLoc declaration_loc;
    vector<string> endpoints, codelines;
    VulDebugLocs codelines_debug;
};

struct VulTempRegister {
    VulRegisterRole role = VulRegisterRole::Ordinary;
    VulDebugLoc declaration_loc;
    string name;
    string type;
    string portnum;
    vector<string> dims;
    vector<string> reset_codelines;
    VulDebugLocs reset_codelines_debug;
};

struct VulTempWire {
    string name;
    string type;
    vector<string> reset_codelines;
    VulDebugLocs reset_codelines_debug;
};

struct VulTempInstance {
    vulir::SourceRef source;
    VulArguments arguments;
    std::shared_ptr<const VulElementBinding> element_binding;
    string clock_phase;
    string clock_domain;
    string clock_div;
    string name;
    string module_name;
    vector<string> array_dims;
    vector<pair<ConfigRealValue, string>> coordinate_bindings; // evaluated axis -> parameter name
};

struct VulTempChildServiceUse {
    vulir::Child child;
    string service_name;
    string alias_name;
    vector<string> dims;
    bool has_dims = false;
    VulBoundPort signature;
};

struct VulTempChildQueryUse {
    vulir::Child child;
    string query_name;
    string alias_name;
    string ret_type;
    vector<string> dims;
    bool has_dims = false;
};

struct VulTempBRAM {
    string name;
    string data_type;
    string addr_size;
    string read_ports;
    string write_ports;
    bool mode_1rw = false;
};

struct VulTempDigitalROM {
    string name;
    string data_width;
    string addr_size;
    string read_ports;
    string init_path, slot;
    bool discover = false;
};

struct VulTempKeyed {
    string name, key, value, hash_type, hash_expr;
    string read_ports = "1", write_ports = "1";
};

struct VulTempPriorityQueue : VulTempKeyed {
    string depth, priority_bits;
    string order = "max_first", mode = "read_first";
};

struct VulTempIDPool {
    string name, size;
    string alloc_ports = "1", free_ports = "1";
    string policy = "lowest", mode = "free_first";
};

struct VulTempLinkedList {
    string name, type, depth;
    string read_ports = "1", write_ports = "1", mode = "read_first";
    string head_reads, tail_reads, head_writes, tail_writes;
    string head_mode, tail_mode, end_priority = "head_first";
};

struct VulTempMap : VulTempKeyed {
    string ways = "1", sets = "1", policy = "fifo", mode = "read_first";
    bool sync;
};

struct VulTempQueue {
    string name;
    string type;
    string depth;
    string enq_width;
    string deq_width;
};

struct VulTempAsyncPort {
    string name, type, width;
    bool enq;
};

struct VulTempAsyncQueue : VulTempQueue {
    string enq_alias, deq_alias;
};

// Per-specialization input to instance construction. The editable module
// and all inactive declarations live exclusively in the VULIR document.
struct VulBoundModule {
    VulBindings bindings;
    VulStaticConfigLib bound_constants;
    vector<VulTempAsyncPort> async_ports;
    vector<VulTempAsyncQueue> async_queues;
    struct AsyncConnection { vulir::AsyncRef left, right; vulir::SourceRef source; };
    vector<AsyncConnection> async_connections;
    vulir::SourceRef definitionSource;
    std::map<string,vulir::SourceRef> portSources;
    vector<string> simulation_headers;
    bool interface_only = false;
    string name;
    string filepath;
    vector<vulir::Node> bundles;
    vector<VulBoundPort> requests;
    vector<VulTempServ> services;
    vector<VulTempQuery> queries;
    vector<VulTempRegister> registers;
    vector<VulTempPipeline> pipelines;
    vector<VulStagedPipeline> staged_pipelines;
    vector<VulTempWire> wires;
    vector<VulTempBRAM> brams;
    vector<VulTempDigitalROM> roms;
    vector<VulTempPriorityQueue> priority_queues;
    vector<VulTempIDPool> id_pools;
    vector<VulTempLinkedList> linked_lists;
    vector<VulTempMap> maps;
    vector<VulTempQueue> queues;
    vector<VulTempInstance> instances;
    vector<VulTickBlock> tick_blocks;
    struct Connection {
        vulir::Endpoint from, to;
        VulDebugLoc source_loc;
        vulir::SourceRef source;
    };
    vector<Connection> req_connections;
    vector<VulTempChildServiceUse> child_service_uses;
    vector<VulTempChildQueryUse> child_query_uses;
    vector<string> helper_codes;
    VulDebugLocs helper_codes_debug;
    unordered_map<string, VulDebugLoc> declaration_locs;
};
