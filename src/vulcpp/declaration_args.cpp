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

#include "declaration_args.hpp"
#include "type.h"

#include "common.hpp"
#include "../stringop.hpp"
#include <algorithm>
#include <map>
#include <set>

using namespace cppparse;
using stringop::trim;

namespace {
struct Spec {
    vector<string> keys;
    size_t prefix;
    vector<string> required;
    bool business = false;
    bool instance = false;
};

const std::map<string, Spec> specs = {
    {"CONFIG", {{"name", "value"}, 2, {"name", "value"}}},
    {"PARAMETER", {{"name", "value"}, 2, {"name", "value"}}},
    {"BOOL_PARAMETER", {{"name", "value"}, 2, {"name", "value"}}},
    {"TYPE_PARAMETER", {{"name", "type"}, 2, {"name"}}},
    {"DERIVED", {{"name", "value"}, 2, {"name", "value"}}},
    {"EXPORT_VALUE", {{"name", "value"}, 2, {"name", "value"}}},
    {"EXPORT_TYPE", {{"name", "type"}, 2, {"name", "type"}}},
    {"REQUIRE", {{"expr", "message"}, 2, {"expr", "message"}}},
    {"WHEN", {{"expr"}, 1, {"expr"}}},
    {"MODULE_ALIAS", {{"name", "module"}, 2, {"name", "module"}, false, true}},
    {"STRUCT", {{"name"}, 1, {"name"}}},
    {"ENUM", {{"name"}, 1, {"name"}}},
    {"ALIAS", {{"name", "type", "dims"}, 2, {"name", "type"}}},
    {"STAGED_PIPELINE_ATTR", {{"name"}, 1, {"name"}}},
    {"STAGE", {{"name"}, 1, {"name"}}},
    {"PIPEVAR", {{"name", "type"}, 2, {"name", "type"}}},
    {"STATE", {{"name", "type"}, 2, {"name", "type"}}},
    {"PIPELINE_ATTR", {{"name", "latency", "decomp"}, 2, {"name"}}},
    {"PIPELINE_REQUEST", {{"name", "stage"}, 2, {"name", "stage"}}},
    {"IREG", {{"name", "type", "ports"}, 2, {"name", "type"}}},
    {"OREG", {{"name", "type"}, 2, {"name", "type"}}},
    {"IVALID", {{"name", "ports"}, 1, {"name"}}},
    {"OVALID", {{"name"}, 1, {"name"}}},
    {"REGISTER", {{"name", "type", "ports", "dims"}, 2, {"name", "type"}}},
    {"WIRE", {{"name", "type"}, 2, {"name", "type"}}},
    {"REQUEST", {{"name", "handshake", "dims"}, 1, {"name"}, true}},
    {"SERVICE", {{"name", "handshake", "dims", "priority", "ready"}, 1, {"name"}, true}},
    {"QUERY", {{"name", "type", "debug"}, 3, {"name", "type"}}},
    {"SERVICE_IMPL", {{"name", "ready"}, 1, {"name"}}},
    {"QUERY_IMPL", {{"name"}, 1, {"name"}}},
    {"ASYNCENQ", {{"name", "type", "width"}, 1, {"name"}}},
    {"ASYNCDEQ", {{"name", "type", "width"}, 1, {"name"}}},
    {"ASYNCQUEUE", {{"name", "type", "depth", "enq_width", "deq_width", "enq", "deq", "enq_alias", "deq_alias"}, 3, {"name", "type", "depth"}}},
    {"CHILD_INSTANCE", {{"module", "name", "dims", "clock_div", "clock_domain", "clock_phase"}, 2, {"module", "name"}, false, true}},
    {"USE_CHILD_SERVICE", {{"instance", "service", "alias", "dims"}, 3, {"instance", "service", "alias"}, true}},
    {"USE_CHILD_QUERY", {{"instance", "query", "alias", "type", "dims"}, 4, {"instance", "query", "alias", "type"}}},
    {"BRAM", {{"name", "type", "size", "read_ports", "write_ports", "mode"}, 3, {"name", "type", "size"}}},
    {"ROM", {{"name", "data_width", "size", "read_ports", "init"}, 3, {"name", "data_width", "size", "init"}}},
    {"PRIORITYQUEUE", {{"name", "key", "depth", "read_ports", "write_ports", "priority_bits",
                       "order", "mode", "hash"}, 3, {"name", "key", "depth"}}},
    {"PRIORITYMAP", {{"name", "key", "value", "depth", "read_ports", "write_ports", "priority_bits",
                     "order", "mode", "hash"}, 4, {"name", "key", "value", "depth"}}},
    {"IDPOOL", {{"name", "size", "alloc_ports", "free_ports", "policy", "mode"}, 2, {"name", "size"}}},
    {"LINKEDLIST", {{"name", "type", "depth", "read_ports", "write_ports", "mode",
                     "head_read_ports", "head_write_ports", "tail_read_ports", "tail_write_ports",
                     "head_mode", "tail_mode", "end_priority"}, 3, {"name", "type", "depth"}}},
    {"SET", {{"name", "key", "ways", "sets", "policy", "hash", "read_ports", "write_ports"}, 2, {"name", "key"}}},
    {"MAP", {{"name", "key", "value", "ways", "sets", "policy", "hash", "read_ports", "write_ports"}, 3, {"name", "key", "value"}}},
    {"SYNCSET", {{"name", "key", "ways", "sets", "policy", "hash", "mode", "read_ports", "write_ports"}, 2, {"name", "key"}}},
    {"SYNCMAP", {{"name", "key", "value", "ways", "sets", "policy", "hash", "mode", "read_ports", "write_ports"}, 3, {"name", "key", "value"}}},
    {"QUEUE", {{"name", "type", "depth", "enq_width", "deq_width"}, 3, {"name", "type", "depth"}}},
    {"CONNECT_CR_CS", {{"srcchild", "srcreq", "dstchild", "dstserv"}, 4, {"srcchild", "srcreq", "dstchild", "dstserv"}}},
    {"CONNECT_CR_S", {{"srcchild", "srcreq", "dstserv"}, 3, {"srcchild", "srcreq", "dstserv"}}},
    {"CONNECT_CR_R", {{"srcchild", "srcreq", "dstreq"}, 3, {"srcchild", "srcreq", "dstreq"}}},
    {"CONNECT_S_CS", {{"srcserv", "dstchild", "dstserv"}, 3, {"srcserv", "dstchild", "dstserv"}}},
    {"VERSION", {{"name"}, 1, {"name"}}},
    {"USE_VERSION", {{"name"}, 1, {"name"}}},
    {"TOP", {{"path"}, 1, {"path"}}},
    {"PROJECT", {{"path"}, 1, {"path"}}},
    {"HELPER", {{}, 0, {}}}, {"INTERFACE", {{}, 0, {}}},
    {"TICK_IMPL", {{}, 0, {}}}, {"GLOBAL", {{}, 0, {}}},
    {"SIMULATION", {{}, 0, {}}},
};

const std::map<string, string> removed = {
    {"ALIAS_ARRAY1", "ALIAS(..., dims=[N])"},
    {"ALIAS_ARRAY2", "ALIAS(..., dims=[N1,N2])"},
    {"REGISTER_MUL", "REGISTER(..., ports=N)"},
    {"REGISTER_ARRAY1", "REGISTER(..., ports=P, dims=[N])"},
    {"REQUEST_READY", "REQUEST(..., handshake=true)"},
    {"SERVICE_READY", "SERVICE(..., ready=condition)"},
    {"SERVICE_PRIO", "SERVICE(..., priority=P)"},
    {"SERVICE_PRIO_READY", "SERVICE(..., priority=P, ready=condition)"},
    {"CHILD_INSTANCE_ARRAY1", "CHILD_INSTANCE(..., dims=[N])"},
    {"CHILD_INSTANCE_ARRAY2", "CHILD_INSTANCE(..., dims=[N1,N2])"},
    {"USE_CHILD_SERVICE_PORT", "USE_CHILD_SERVICE(...)"},
    {"BRAM_1RW", "BRAM(..., mode=1rw)"},
    {"QUEUE_MP", "QUEUE(..., enq_width=E, deq_width=D)"},
    {"REQUEST_PORT", "REQUEST(...)"}, {"SERVICE_PORT", "SERVICE(...)"},
    {"SERVICE_COND_IMPL", "SERVICE(..., ready=condition) { ... }"},
    {"SERVICE_LOGIC_IMPL", "SERVICE(...) { ... }"},
};
}

MacroEntry normalizeDeclaration(const MacroEntry &entry, const string &location) {
    if (entry.name == "STAGED_PIPELINE") {
        MacroEntry head = entry;
        head.name = "STAGED_PIPELINE_ATTR";
        head.args.resize(std::min<size_t>(1, head.args.size()));
        auto normalized = normalizeDeclaration(head, location);
        normalized.name = entry.name;
        normalized.args.insert(normalized.args.end(), entry.args.begin() + 1, entry.args.end());
        return normalized;
    }
    if (entry.name == "PIPELINE") {
        MacroEntry attributes = entry;

        size_t count = 0;
        while (count < entry.args.size()) {
            auto a = trim(entry.args[count]);
            const auto open = a.find('(');
            const string kind = trim(a.substr(0, open));
            if (kind == "IREG" || kind == "OREG" || kind == "IVALID" || kind == "OVALID" || kind == "REQUEST") break;
            ++count;
        }
        // Normalize fixed attributes independently of the nested declaration tail.
        attributes.args.resize(count);
        attributes.name = "PIPELINE_ATTR";
        auto normalized = normalizeDeclaration(attributes, location);
        // Keep the latency slot distinct when a request-only pipeline
        // supplies decomp but infers latency from its last REQUEST.
        // An omitted decomp is distinct from an explicit zero in VULIR.
        string decomp;
        if (normalized.args.back().starts_with("decomp=")) {
            decomp = normalized.args.back().substr(7);
            normalized.args.pop_back();
        }
        if (normalized.args.size() == 1) {
            bool request = false, output = false;
            for (size_t i = count; i < entry.args.size(); ++i) {
                const auto kind = trim(entry.args[i].substr(0, entry.args[i].find('(')));
                request |= kind == "REQUEST";
                output |= kind == "OREG" || kind == "OVALID";
            }
            if (!request || output)
                throw VulException("PIPELINE requires parameter 'latency' at " + (location.empty() ?
                    "line " + std::to_string(entry.pos.line + 1) : location));
            normalized.args.emplace_back(); // Infer from the last request after parameter specialization.
        }
        normalized.args.push_back(decomp);
        normalized.name = "PIPELINE";
        normalized.arg_pos.assign(normalized.args.size(), entry.pos);
        for (size_t i = count; i < entry.args.size(); ++i) {
            normalized.args.push_back(entry.args[i]);
            normalized.arg_pos.push_back(i < entry.arg_pos.size() ? entry.arg_pos[i] : entry.pos);
        }
        return normalized;
    }
    auto fail = [&](const string &message) -> void {
        const string position = location.empty()
            ? "line " + std::to_string(entry.pos.line + 1) + ", column " + std::to_string(entry.pos.column + 1)
            : location;
        throw VulException((entry.name == "PIPELINE_ATTR" ? string("PIPELINE") : entry.name) + " " + message + " at " + position);
    };
    if (entry.name == "MODULE_PARAMETER")
        fail("E_ARG: module arguments are reserved and not yet supported");
    if ((entry.name == "SERVICE_IMPL" || entry.name == "QUERY_IMPL") && !entry.has_body)
        fail("E_INTERFACE: requires an implementation block");
    if (entry.name == "OPTION_PARAMETER") {
        if (entry.has_body || entry.args.size() < 3) fail("E_ARG: expected (name, default, item, ...)");
        if (!isValidIdentifier(entry.args[0])) fail("E_ARG: invalid option name " + entry.args[0]);
        std::set<string> items;
        for (size_t i = 2; i < entry.args.size(); ++i)
            if (!isValidIdentifier(entry.args[i]) || !items.insert(entry.args[i]).second)
                fail("E_ARG: invalid or repeated option " + entry.args[i]);
        if (!items.contains(entry.args[1])) fail("E_ARG: invalid default option " + entry.args[1]);
        return entry;
    }
    if (auto old = removed.find(entry.name); old != removed.end())
        fail("has been removed; use " + old->second);
    auto found = specs.find(entry.name);
    if (found == specs.end()) return entry; // Scope registries diagnose unknown macros.
    const auto &spec = found->second;
    std::map<string, string> values;
    vector<string> tail;
    std::set<string> instance_keys;
    bool named = false, business = false;
    size_t positional = 0;
    for (const auto &raw : entry.args) {
        const string arg = trim(raw);
        if (arg.empty()) fail("has an empty argument");
        if (arg.starts_with("ARG(") || arg.starts_with("RESP(")) {
            if (!spec.business) fail("does not accept ARG/RESP parameters");
            business = true;
            tail.push_back(arg);
            continue;
        }
        if (business) fail("attributes must precede ARG/RESP parameters");
        // At the hash slot, keep KeyHash positional so mode and port counts
        // can follow it. Elsewhere it is shorthand for the named hash attribute.
        if (arg.starts_with("KeyHash(") &&
            std::find(spec.keys.begin(), spec.keys.end(), "hash") != spec.keys.end() &&
            (named || positional >= spec.keys.size() || spec.keys[positional] != "hash")) {
            if (!values.emplace("hash", arg).second) fail("duplicate KeyHash");
            named = true;
            continue;
        }
        auto attr = parseKeyValueArg(arg);
        string key, value;
        if (attr) {
            named = true;
            key = attr->first;
            value = attr->second;
            if (spec.instance && key.starts_with("COORD("))
                fail("COORD(dim)=name has been removed; use PARAM(name)=COORD(dim)");
            if (spec.instance && key.starts_with("MODULE("))
                fail("E_ARG: module arguments are reserved and not yet supported");
            if (spec.instance && (key.starts_with("TYPE(") || key.starts_with("OPTION(")) && key.back() == ')') {
                const auto split = key.find('(') + 1;
                const auto name = trim(key.substr(split, key.size() - split - 1));
                if (!isValidIdentifier(name) || value.empty()) fail("E_ARG: malformed argument '" + key + "'");
                if (!instance_keys.insert(name).second) fail("E_ARG: duplicate argument " + name);
                tail.push_back(key.substr(0, split) + name + ")=" + value);
                continue;
            }
            if (spec.instance && key.starts_with("PARAM(") && key.back() == ')') {
                pair<string, string> parameter;
                try {
                    parameter = parseParameterOverrideArg(arg, entry.name);
                    parseCoordinateBindingValue(parameter.second);
                } catch (const VulException &e) { fail(e.getError().msg); }
                key = "PARAM(" + parameter.first + ")";
                // A parameter has one slot whether its value is a constant or
                // an instance coordinate. Whitespace cannot bypass uniqueness.
                if (!instance_keys.insert(parameter.first).second)
                    fail("E_ARG: attribute '" + key + "' is specified more than once");
                tail.push_back(key + "=" + parameter.second);
                continue;
            }
            if (std::find(spec.keys.begin(), spec.keys.end(), key) == spec.keys.end()) {
                string hint;
                if (key == "array" || key == "dim") hint = "; use dims=[...]";
                if (key == "portnum") hint = "; use ports=...";
                if (spec.instance) hint = "; parameter overrides require PARAM(name)=value";
                fail("has unknown attribute '" + key + "'" + hint);
            }
        } else {
            if (arg.starts_with("ARRAY(")) fail("ARRAY(...) has been removed; use dims=[...]");
            if (named) fail("positional attributes cannot follow named attributes");
            if (positional >= spec.keys.size()) fail("has too many positional arguments");
            key = spec.keys[positional++];
            value = arg;
        }
        if (value.empty()) fail("attribute '" + key + "' cannot be empty");
        if (!values.emplace(key, value).second)
            fail("attribute '" + key + "' is specified more than once");
        if (key == "dims") {
            try {
                vector<string> dims;
                appendDimList(dims, value);
            } catch (const VulException &e) { fail(e.getError().msg); }
        }
    }
    for (const auto &key : spec.required)
        if (!values.count(key)) fail("requires parameter '" + key + "'");
    if ((entry.name == "SERVICE_IMPL" || entry.name == "QUERY_IMPL") &&
        !isValidIdentifier(values.at("name")))
        fail("E_INTERFACE: invalid inherited port name " + values.at("name"));
    if ((entry.name == "PARAMETER" || entry.name == "BOOL_PARAMETER" || entry.name == "TYPE_PARAMETER" ||
         entry.name == "DERIVED" || entry.name == "EXPORT_TYPE" || entry.name == "EXPORT_VALUE" ||
         entry.name == "MODULE_ALIAS") && !isValidIdentifier(values.at("name")))
        fail("E_ARG: invalid name " + values.at("name"));
    MacroEntry out = entry;
    out.args.clear();
    for (size_t i = 0; i < spec.keys.size(); ++i) {
        const auto &key = spec.keys[i];
        if (auto value = values.find(key); value != values.end())
            out.args.push_back(i < spec.prefix ? value->second : key + "=" + value->second);
    }
    out.args.insert(out.args.end(), tail.begin(), tail.end());
    return out;
}
