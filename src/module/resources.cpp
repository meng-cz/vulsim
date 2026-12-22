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

#include "detail.hpp"
#include "configexpr.hpp"
#include "type.h"
#include "types/layout.hpp"
#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace vulmodule::detail {

void staticalizeResources(InstantiationContext &ctx) {
    auto &instance = ctx.instance;
    const auto &temp = ctx.temp;
    const auto &local_config_lib = ctx.local_config_lib;
    vulgeneric::PackedLayout layout(ctx.local_config_library);
    auto capacity = [](ConfigRealValue depth, uint64_t bits, const string &resource) {
        if (depth < 1 || !bits || uint64_t(depth) > UINT64_MAX / bits || depth > UINT32_MAX)
            throw VulException("E_CONSTRAINT: invalid depth or capacity overflow for " + resource);
    };
    // registers
    for (const auto &reg : temp.registers) {
        VulErrorContextGuard _err{"Processing register '" + reg.name + "'"};
        VulStaticRegister static_reg;
        static_reg.name = reg.name;
        static_reg.role = reg.role;
        static_reg.declaration_loc = reg.declaration_loc;
        VulErrorContextGuard register_location{reg.declaration_loc.file + ":" + std::to_string(reg.declaration_loc.line)};
        static_reg.signature = parseTypeSignature(reg.type, local_config_lib);
        static_reg.ports = 1;
        if (!reg.portnum.empty()) {
            ConfigRealValue portnum_value = calculateConstexprValue(reg.portnum, local_config_lib);
            if (reg.role == VulRegisterRole::Ordinary && (portnum_value < 1 || portnum_value > UINT32_MAX))
                throw VulException("E_CONSTRAINT: register ports must be positive and fit uint32_t");
            static_reg.ports = portnum_value;
        }
        if (reg.role != VulRegisterRole::Ordinary) {
            const auto ports = reg.portnum.empty() ? 1 : calculateConstexprValue(reg.portnum, local_config_lib);
            if (ports < 1 || ports >= 64 || (pipelineOutput(reg.role) && ports != 1))
                throw VulException("Invalid pipeline register ports: " + reg.name);
            if (!reg.dims.empty()) throw VulException("Pipeline register does not accept dims: " + reg.name);
            // Follow value aliases, but do not reject arrays contained in a struct.
            auto type = static_reg.signature.type;
            std::unordered_set<string> visited;
            while (visited.insert(type).second) {
                string compact = type;
                compact.erase(std::remove_if(compact.begin(), compact.end(), [](unsigned char c) { return std::isspace(c); }), compact.end());
                if (compact.starts_with("std::array<") || compact.find('[') != string::npos)
                    throw VulException("Pipeline register requires a non-array type: " + reg.name);
                auto alias = std::find_if(ctx.local_config_library.begin(), ctx.local_config_library.end(), [&](const auto &bundle) { return bundle.name == type; });
                if (alias == ctx.local_config_library.end() || !alias->is_alias || alias->members.empty()) break;
                const auto &target = alias->members.front();
                if (!target.dims.empty()) throw VulException("Pipeline register requires a non-array type: " + reg.name);
                type = target.type.type;
            }
        }
        static_reg.reset_codelines = reg.reset_codelines;
        static_reg.reset_codelines_debug = reg.reset_codelines_debug;
        uint64_t bits = layout.type(static_reg.signature).width;
        for (const auto &dim : reg.dims) {
            ConfigRealValue dim_value = calculateConstexprValue(dim, local_config_lib);
            if (reg.role != VulRegisterRole::Ordinary && dim_value <= 0) throw VulException("Pipeline array dimension must be positive");
            capacity(dim_value, bits, reg.name);
            bits *= dim_value;
            static_reg.dims.push_back(dim_value);
        }
        instance.registers.push_back(std::move(static_reg));
    }

    std::unordered_set<string> pipeline_requests;
    for (const auto &pipe : temp.pipelines) {
        VulStaticPipeline result;
        result.name = pipe.name;
        result.declaration_loc = pipe.declaration_loc;
        VulErrorContextGuard pipeline_location{pipe.declaration_loc.file + ":" + std::to_string(pipe.declaration_loc.line)};
        ConfigRealValue last = 0;
        for (const auto &[name, expression] : pipe.requests) {
            if (!instance.requests.contains(name)) throw VulException("Unknown PIPELINE REQUEST: " + name);
            if (!pipeline_requests.insert(name).second) throw VulException("REQUEST belongs to multiple pipelines: " + name);
            const auto stage = calculateConstexprValue(expression, local_config_lib);
            if (stage < 1 || stage > 2147483647) throw VulException("PIPELINE REQUEST stage must be a positive int: " + name);
            result.requests.emplace(name, static_cast<int>(stage));
            last = std::max(last, stage);
        }
        const auto latency = pipe.latency.empty() ? last : calculateConstexprValue(pipe.latency, local_config_lib);
        if (latency <= 0 || latency > 2147483647) throw VulException("PIPELINE latency must be a positive int: " + pipe.name);
        if (last > latency) throw VulException("PIPELINE REQUEST stage exceeds latency: " + pipe.name);
        result.latency = static_cast<int>(latency);
        const auto decomp = calculateConstexprValue(pipe.decomp, local_config_lib);
        if (decomp != 0 && decomp != 1)
            throw VulException("PIPELINE decomp must be 0 or 1: " + pipe.name);
        result.decomp = decomp == 1;
        result.endpoints = pipe.endpoints;
        result.codelines = pipe.codelines;
        result.codelines_debug = pipe.codelines_debug;
        instance.pipelines.push_back(std::move(result));
    }

    // wires
    for (const auto &wire : temp.wires) {
        VulErrorContextGuard _err{"Processing wire '" + wire.name + "'"};
        VulStaticWire static_wire;
        static_wire.name = wire.name;
        static_wire.signature = parseTypeSignature(wire.type, local_config_lib);
        static_wire.reset_codelines = wire.reset_codelines;
        static_wire.reset_codelines_debug = wire.reset_codelines_debug;
        instance.wires.push_back(std::move(static_wire));
    }

    auto log2ceil = [](uint64_t x) -> uint64_t {
        if (x == 0) return 0;
        uint64_t power = 1;
        uint64_t exp = 0;
        while (power < x) {
            power <<= 1;
            ++exp;
        }
        return exp;
    };

    // brams
    for (const auto &bram : temp.brams) {
        VulErrorContextGuard _err{"Processing BRAM '" + bram.name + "'"};
        VulStaticBRAM static_bram;
        static_bram.name = bram.name;
        static_bram.data_type = parseTypeSignature(bram.data_type, local_config_lib);
        static_bram.addr_size = calculateConstexprValue(bram.addr_size, local_config_lib);
        if (static_bram.addr_size <= 1) {
            throw VulException("BRAM addr_size must be greater than 1");
        }
        capacity(static_bram.addr_size, layout.type(static_bram.data_type).width, bram.name);
        static_bram.addr_width = static_cast<ConfigRealValue>(log2ceil(static_cast<uint64_t>(static_bram.addr_size)));
        const auto read_ports = calculateConstexprValue(bram.read_ports, local_config_lib);
        const auto write_ports = calculateConstexprValue(bram.write_ports, local_config_lib);
        if (bram.mode_1rw) {
            if (read_ports != 1 || write_ports != 1)
                throw VulException("BRAM mode=1rw requires read_ports=1 and write_ports=1");
            static_bram.read_ports = 0;
            static_bram.write_ports = 0;
        } else {
            static_bram.read_ports = read_ports;
            static_bram.write_ports = write_ports;
        }
        instance.brams.push_back(std::move(static_bram));
    }

    // digital ROMs
    for (const auto &rom : temp.roms) {
        VulErrorContextGuard _err{"Processing ROM '" + rom.name + "'"};
        VulStaticDigitalROM static_rom;
        static_rom.name = rom.name;
        static_rom.data_width = calculateConstexprValue(rom.data_width, local_config_lib);
        static_rom.addr_size = calculateConstexprValue(rom.addr_size, local_config_lib);
        if (static_rom.addr_size <= 1) {
            throw VulException("ROM addr_size must be greater than 1");
        }
        if (static_rom.data_width < 1 || static_rom.data_width > UINT32_MAX)
            throw VulException("E_CONSTRAINT: invalid ROM data width for " + rom.name);
        capacity(static_rom.addr_size, static_rom.data_width, rom.name);
        static_rom.addr_width = static_cast<ConfigRealValue>(log2ceil(static_cast<uint64_t>(static_rom.addr_size)));
        static_rom.read_ports = calculateConstexprValue(rom.read_ports, local_config_lib);
        static_rom.init_path = rom.init_path;
        instance.roms.push_back(std::move(static_rom));
    }

    auto positive = [&](const string &expr, const string &attr) -> uint32_t {
        const auto n = calculateConstexprValue(expr, local_config_lib);
        if (n < 1 || n > INT32_MAX) throw VulException(attr + " must be a positive signed 32-bit integer");
        return n;
    };
    auto keyed = [&](const VulTempKeyed &decl, VulStaticKeyed &table) {
        table.name = decl.name;
        table.has_value = !decl.value.empty();
        table.key = parseTypeSignature(decl.key, local_config_lib);
        table.value = parseTypeSignature(table.has_value ? decl.value : "bool", local_config_lib);
        table.custom_hash = !decl.hash_type.empty();
        table.hash = table.custom_hash ? parseTypeSignature(decl.hash_type, local_config_lib) : table.key;
        table.hash_expr = decl.hash_expr.empty() ? "key" : decl.hash_expr;
        auto integer = [&](VulStaticTypeSignature type) {
            for (size_t i = 0; i <= ctx.local_config_library.size(); ++i) {
                if (type.uint_length > 0 || isBasicVulType(type.type)) return true;
                const auto &lib = ctx.local_config_library;
                auto it = std::find_if(lib.begin(), lib.end(), [&](const auto &b) { return b.name == type.type; });
                if (it == lib.end() || !it->is_alias || it->members.empty() || !it->members[0].dims.empty()) break;
                type = it->members[0].type;
            }
            return false;
        };
        if (!integer(table.hash)) throw VulException("KeyHash with integer or Int<N> type required");
        layout.type(table.hash);
        layout.type(table.key);
        layout.type(table.value);
        vector<FlatField> hash_fields;
        flatten_type_signature(table.hash, ctx.local_config_library, "hash", table.hash_width, hash_fields);
        flatten_type_signature(table.key, ctx.local_config_library, "key", table.key_width, table.key_fields);
        flatten_type_signature(table.value, ctx.local_config_library, "value", table.value_width, table.value_fields);
        if (!table.key_width || !table.value_width) throw VulException("Empty key or value");
    };
    for (const auto &decl : temp.priority_queues) {
        const string kind = decl.value.empty() ? "PRIORITYQUEUE" : "PRIORITYMAP";
        VulErrorContextGuard guard{"Processing " + kind + " '" + decl.name + "'"};
        VulStaticPriorityQueue q;
        keyed(decl, q);
        q.depth = positive(decl.depth, "depth");
        q.read_ports = positive(decl.read_ports, "read_ports");
        q.write_ports = positive(decl.write_ports, "write_ports");
        q.priority_bits = decl.priority_bits.empty() ? q.hash_width : positive(decl.priority_bits, "priority_bits");
        if (q.priority_bits > q.hash_width) throw VulException("priority_bits exceeds the KeyHash or key width");
        if (decl.order != "min_first" && decl.order != "max_first")
            throw VulException(kind + " order must be min_first or max_first");
        if (decl.mode != "read_first" && decl.mode != "write_first")
            throw VulException(kind + " mode must be read_first or write_first");
        q.min_first = decl.order == "min_first";
        q.write_first = decl.mode == "write_first";
        instance.priority_queues.push_back(std::move(q));
    }

    for (const auto &decl : temp.id_pools) {
        VulErrorContextGuard guard{"Processing IDPOOL '" + decl.name + "'"};
        VulStaticIDPool pool;
        pool.name = decl.name;
        pool.size = positive(decl.size, "size");
        pool.alloc_ports = positive(decl.alloc_ports, "alloc_ports");
        pool.free_ports = positive(decl.free_ports, "free_ports");
        if (decl.policy != "lowest" && decl.policy != "round_robin")
            throw VulException("IDPOOL policy must be lowest or round_robin");
        if (decl.mode != "free_first" && decl.mode != "alloc_first")
            throw VulException("IDPOOL mode must be free_first or alloc_first");
        pool.round_robin = decl.policy == "round_robin";
        pool.free_first = decl.mode == "free_first";
        instance.id_pools.push_back(std::move(pool));
    }

    for (const auto &decl : temp.linked_lists) {
        VulErrorContextGuard guard{"Processing LINKEDLIST '" + decl.name + "'"};
        VulStaticLinkedList list;
        list.name = decl.name;
        list.type = parseTypeSignature(decl.type, local_config_lib);
        layout.type(list.type);
        flatten_type_signature(list.type, ctx.local_config_library, "value", list.width, list.fields);
        if (!list.width) throw VulException("Empty LINKEDLIST element");
        const auto depth = calculateConstexprValue(decl.depth, local_config_lib);
        if (depth < 1 || depth > INT32_MAX) throw VulException("LINKEDLIST depth must be positive");
        list.depth = depth;
        auto ports = [&](const string &expr) -> uint32_t {
            const auto n = calculateConstexprValue(expr, local_config_lib);
            if (n < 0 || n > INT32_MAX) throw VulException("LINKEDLIST port count must be nonnegative");
            return n;
        };
        const auto default_reads = ports(decl.read_ports);
        const auto default_writes = ports(decl.write_ports);
        list.head_reads = decl.head_reads.empty() ? default_reads : ports(decl.head_reads);
        list.tail_reads = decl.tail_reads.empty() ? default_reads : ports(decl.tail_reads);
        list.head_writes = decl.head_writes.empty() ? default_writes : ports(decl.head_writes);
        list.tail_writes = decl.tail_writes.empty() ? default_writes : ports(decl.tail_writes);
        const auto reads = list.head_reads + list.tail_reads;
        const auto writes = list.head_writes + list.tail_writes;
        if (!reads || !writes || reads > INT32_MAX || writes > INT32_MAX)
            throw VulException("LINKEDLIST needs positive total read and write port counts fitting a signed int");
        auto write_first = [](const string &mode) {
            if (mode != "read_first" && mode != "write_first")
                throw VulException("LINKEDLIST mode must be read_first or write_first");
            return mode == "write_first";
        };
        const bool default_mode = write_first(decl.mode);
        list.head_write_first = decl.head_mode.empty() ? default_mode : write_first(decl.head_mode);
        list.tail_write_first = decl.tail_mode.empty() ? default_mode : write_first(decl.tail_mode);
        if (decl.end_priority != "head_first" && decl.end_priority != "tail_first")
            throw VulException("LINKEDLIST end_priority must be head_first or tail_first");
        list.tail_first = decl.end_priority == "tail_first";
        instance.linked_lists.push_back(std::move(list));
    }

    for (const auto &decl : temp.maps) {
        VulErrorContextGuard guard{"Processing map/set '" + decl.name + "'"};
        VulStaticMap table;
        keyed(decl, table);
        table.sync = decl.sync;
        const auto ways = calculateConstexprValue(decl.ways, local_config_lib);
        const auto sets = calculateConstexprValue(decl.sets, local_config_lib);
        if (ways < 1 || sets < 1 || ways > 2147483647 / sets)
            throw VulException("ways and sets must be positive and capacity must fit a signed int");
        const auto reads = calculateConstexprValue(decl.read_ports, local_config_lib);
        const auto writes = calculateConstexprValue(decl.write_ports, local_config_lib);
        if (reads < 1 || writes < 1 || reads > INT32_MAX || writes > INT32_MAX)
            throw VulException("read_ports and write_ports must be positive 32-bit integers");
        table.read_ports = reads;
        table.write_ports = writes;
        table.ways = ways;
        table.sets = sets;
        if (decl.policy == "fifo") table.policy = VulStaticMap::FIFO;
        else if (decl.policy == "lru") table.policy = VulStaticMap::LRU;
        else if (decl.policy == "mru") table.policy = VulStaticMap::MRU;
        else throw VulException("Expected policy=fifo, lru or mru");
        if (decl.mode != "read_first" && decl.mode != "write_first")
            throw VulException("Expected mode=read_first or write_first");
        table.write_first = decl.mode == "write_first";
        instance.maps.push_back(std::move(table));
    }

    // queues
    for (const auto &queue : temp.queues) {
        VulErrorContextGuard _err{"Processing queue '" + queue.name + "'"};
        VulStaticQueue static_queue;
        static_queue.name = queue.name;
        static_queue.type = parseTypeSignature(queue.type, local_config_lib);
        static_queue.depth = calculateConstexprValue(queue.depth, local_config_lib);
        capacity(static_queue.depth, layout.type(static_queue.type).width, queue.name);
        static_queue.enq_width = calculateConstexprValue(queue.enq_width, local_config_lib);
        static_queue.deq_width = calculateConstexprValue(queue.deq_width, local_config_lib);
        instance.queues.push_back(std::move(static_queue));
    }

}

} // namespace vulmodule::detail
