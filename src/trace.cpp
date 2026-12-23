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

#include "trace.hpp"
#include "module/instance.hpp"
#include "project.h"
#include "instance_graph.h"
#include "port_shape.h"
#include "stringop.hpp"

#include <algorithm>
#include <deque>
#include <set>

VulTraceMatcher parseTraceMatcher(const string &text) {
    const size_t dot = text.find('.');
    string instance = text.substr(0, dot);
    string signal = dot == string::npos ? "" : text.substr(dot + 1);
    return {instance.empty() ? "*" : instance, signal.empty() ? "*" : signal};
}

namespace {
struct Segment {
    string base;
    vector<string> indices;
};
using Path = vector<Segment>;

Path parsePath(const string &text, const string &separator) {
    Path path;
    for (size_t start = 0;;) {
        const size_t end = text.find(separator, start);
        const string part = text.substr(start, end - start);
        size_t pos = part.find('[');
        Segment segment{part.substr(0, pos), {}};
        auto invalid = [&] { return VulException("Invalid trace path '" + text + "'"); };
        if (segment.base.empty() || segment.base.find_first_of(":]") != string::npos ||
            (segment.base != "*" && segment.base.find('*') != string::npos)) throw invalid();
        while (pos < part.size()) {
            const size_t close = part.find(']', pos);
            if (part[pos] != '[' || close == string::npos || segment.base == "*") throw invalid();
            string index = stringop::trim(part.substr(pos + 1, close - pos - 1));
            if (index != "*") {
                if (index.empty() || index.find_first_not_of("0123456789") != string::npos) throw invalid();
                index.erase(0, std::min(index.find_first_not_of('0'), index.size()-1));
            }
            segment.indices.push_back(std::move(index));
            pos = close + 1;
        }
        path.push_back(std::move(segment));
        if (end == string::npos) return path;
        start = end + separator.size();
    }
}

bool matches(const Segment &pattern, const Segment &value) {
    if (pattern.base != value.base) return false;
    if (pattern.indices.empty()) return true;
    if (pattern.indices.size() != value.indices.size()) return false;
    for (size_t i = 0; i < pattern.indices.size(); ++i)
        if (pattern.indices[i] != "*" && pattern.indices[i] != value.indices[i]) return false;
    return true;
}

// A standalone star consumes at least one level. Retry the most recent
// star on a mismatch without allocating a DP matrix for every signal.
bool matches(const Path &pattern, const Path &value) {
    size_t i = 0, j = 0, retry = 0, consumed = 0;
    while (j < value.size()) {
        if (i < pattern.size() && pattern[i].base == "*") {
            retry = ++i;
            consumed = ++j;
        } else if (i < pattern.size() && matches(pattern[i], value[j])) {
            ++i;
            ++j;
        } else if (retry) {
            i = retry;
            j = ++consumed;
        } else return false;
    }
    return i == pattern.size();
}

struct Rule {
    Path instance, signal;
    bool matched = false;
};
} // namespace

VulTraceTable parseTraceOptions(const VulStaticProject &project, const vector<VulTraceMatcher> &matchers) {
    VulTraceTable table;
    if (matchers.empty()) return table;
    VulErrorContextGuard context("parsing trace options");
    vector<Rule> rules;
    for (const auto &m : matchers)
        rules.push_back({parsePath(m.instance_path_matcher, "::"), parsePath(m.signal_path_matcher, ".")});

    std::deque<shared_ptr<VulStaticModuleInstance>> todo{project.top_module_instance};
    while (!todo.empty()) {
        const auto node = todo.front();
        todo.pop_front();
        todo.insert(todo.end(), node->children.begin(), node->children.end());
        const string name = node->concatInstancePath("::");
        const auto instance = parsePath(name, "::");
        vector<Rule *> applied;
        for (auto &rule : rules)
            if (matches(rule.instance, instance)) applied.push_back(&rule);
        if (applied.empty()) continue;
        VulErrorContextGuard guard("tracing instance " + name);
        auto bundles = node->local_bundles;
        bundles.insert(bundles.end(), project.global_bundlelib.begin(), project.global_bundlelib.end());
        auto &signals = table[node->instance_id];
        std::set<string> names;
        auto select = [&](VulTracedSignal signal) {
            const auto path = parsePath(signal.signal_path, ".");
            bool selected = false;
            for (auto *rule : applied) {
                // Naming a transaction selects the entire port, including
                // its argument and response subtrees, for that coordinate.
                if (matches(rule->signal, path) ||
                    (signal.kind == TraceKind::Stage && rule->signal.size() == 1 &&
                     rule->signal.front().base != "*" && matches(rule->signal.front(), path.front())) ||
                    (signal.kind != TraceKind::Register && signal.kind != TraceKind::Stage &&
                     rule->signal.size() == 1 &&
                     matches(rule->signal.front(), path.front()))) {
                    rule->matched = selected = true;
                }
            }
            if (!selected) return;
            if (!names.insert(signal.signal_path).second)
                throw VulException("Duplicate trace signal: " + name + "." + signal.signal_path);
            signals.push_back(std::move(signal));
        };
        for (const auto &reg : node->registers) {
            vector<FlatField> fields;
            uint32_t offset = 0;
            const auto &prefix = reg.trace_path.empty() ? reg.name : reg.trace_path;
            flatten_member({prefix, reg.signature, reg.dims}, bundles, prefix, offset, fields);
            for (const auto &f : fields) select({f.name, f.width, f.is_fixint, f.is_signed});
        }
        // Combinational events are sampled once during this local clock's
        // execute phase. Occupancy and payloads above are committed values.
        for (uint32_t index = 0; index < node->tick_blocks.size(); ++index) {
            const auto &tick = node->tick_blocks[index];
            if (tick.staged_pipeline.empty() || tick.stage_name == "__vul_sp_input") continue;
            const auto prefix = tick.staged_pipeline + "." + tick.stage_name + ".";
            for (const auto *control : {"present", "kill", "eval", "blocked", "stop", "flush", "fire"})
                select({prefix + control, 1, false, false, TraceKind::Stage, index});
            select({prefix + "stall_site", 32, false, false, TraceKind::Stage, index});
        }
        auto transaction = [&](const string &port, const VulStaticReqServ &decl,
                               const vector<ConfigRealValue> &dims, uint32_t slot) {
            const string prefix = port + portSubscript(slot, dims) + ".";
            select({prefix + "__call__", 1, false, false, TraceKind::Call, slot});
            if (decl.has_handshake)
                select({prefix + "__return__", 1, false, false, TraceKind::Return, slot});
            auto parameters = [&](const auto &args, TraceKind kind) {
                vector<FlatField> fields;
                uint32_t offset = 0;
                for (const auto &arg : args)
                    flatten_type_signature(arg.type, bundles, prefix + arg.name, offset, fields);
                for (const auto &f : fields) select({f.name, f.width, f.is_fixint, f.is_signed, kind, slot});
            };
            parameters(decl.args, TraceKind::Argument);
            parameters(decl.rets, TraceKind::Response);
        };
        for (const auto *ports : {&node->requests, &node->services})
            for (const auto &[port, decl] : *ports)
                for (uint32_t slot = 0; slot < decl.array_size; ++slot)
                    transaction(port, decl, decl.port_dims, slot);
        if (!node->child_service_uses.empty()) {
            const ConcreteChildIndex children(*node);
            for (const auto &use : node->child_service_uses) {
                const auto &child = children.at(use.instance_name);
                transaction(use.alias_name, child->services.at(use.service_name),
                            node->child_service_shapes.at(use.alias_name), use.alias_index);
            }
        }
    }
    for (size_t i = 0; i < rules.size(); ++i)
        if (!rules[i].matched)
            throw VulException("Trace matcher '" + matchers[i].instance_path_matcher + "." +
                matchers[i].signal_path_matcher + "' matches no signals. Use '::' between instances "
                "and check array dimensions and indices.");
    return table;
}
