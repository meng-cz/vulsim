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

#include "scheduling_stages.hpp"
#include "call_analysis.hpp"
#include "instance.hpp"
#include "elaboration/definition.hpp"
#include "errormsg.hpp"
#include "port_shape.h"
#include <algorithm>
#include <set>

namespace vulmodule::scheduling {
namespace {
void scanCalls(const Domain &domain, BlockId source, const vector<string> &lines,
               uint32_t slot, const VulDebugLocs &locations, vector<BlockId> &edges) {
    using namespace vulmodule::detail;
    const auto &inst = domain.instances.at(ownerId(source));
    if (inst->definition && inst->definition->body != vulcomponent::BodyKind::NativeVul) {
        const auto caller = isTick(source) ? string("tick") : domain.services.at(source).port;
        auto it = inst->definition->calls.find(caller);
        if (it != inst->definition->calls.end())
            for (const auto &name : it->second)
                for (uint32_t i = 0; i < inst->requests.at(name).array_size; ++i)
                    domain.resolve({inst->instance_id, name, i, false}, edges);
        return;
    }

    // Expand ports in lexical call order, independent of hash map iteration.
    std::multimap<size_t, BlockId> ordered;
    auto config = inst->connection_config;
    config["IDX"] = slot;
    vector<ConfigRealValue> service_shape;
    if (!isTick(source)) service_shape = inst->services.at(domain.services.at(source).port).port_dims;
    const string text = activeConstexprCode(lowerPortIndexDims(joinCode(lines), service_shape, config), config);
    auto scan = [&](const string &name) {
        for (const auto &[offset, expression] : transactionCallIndices(text, name)) {
            const size_t line_index = std::count(text.begin(), text.begin() + offset, '\n');
            string location;
            if (line_index < locations.size() && locations[line_index].valid())
                location = " at " + locations[line_index].file + ":" + std::to_string(locations[line_index].line);
            VulErrorContextGuard call_guard("Analyzing transaction call '" + name + "' in " +
                                             inst->concatInstancePath("::", true) + location);
            const bool request = inst->requests.contains(name);
            const auto &dims = request ? inst->requests.at(name).port_dims : inst->child_service_shapes.at(name);
            vector<BlockId> targets;
            for (auto idx : portCallSlots(dims, expression, config)) {
                if (request) {
                    domain.resolve({inst->instance_id, name, idx, false}, targets);
                } else {
                    const auto found = domain.aliases.find({inst->instance_id, name, idx});
                    if (found == domain.aliases.end()) throw VulException("Child service alias index out of range: " + name);
                    domain.resolve(found->second, targets);
                }
            }
            for (auto target : targets) ordered.emplace(offset, target);
        }
    };
    for (const auto &[name, _] : inst->requests) scan(name);
    for (const auto &[name, _] : inst->child_service_shapes) scan(name);
    for (const auto &[_, target] : ordered) edges.push_back(target);
}

// A group (one tick or one pipeline stage) reuses only the callback slots
// that it owns. Keep the original slot index across all reordering passes.
class CallbackOrder {
    std::map<ServiceEndpoint, size_t> positions;
    vector<size_t> slots;
    vector<ServiceEndpoint> ordered;
    vector<ServiceCallback> &callbacks;
public:
    explicit CallbackOrder(vector<ServiceCallback> &out) : callbacks(out) {
        for (size_t i = 0; i < callbacks.size(); ++i) positions.emplace(callbacks[i].endpoint, i);
    }
    void collect(const ServiceNode &node) {
        ServiceEndpoint endpoint{node.port, node.index};
        if (auto it = positions.find(endpoint); it != positions.end()) {
            slots.push_back(it->second);
            ordered.push_back(endpoint);
        }
    }
    void finishGroup() {
        std::sort(slots.begin(), slots.end());
        for (size_t i = 0; i < slots.size(); ++i) callbacks[slots[i]] = {ordered[i], true};
        slots.clear();
        ordered.clear();
    }
};

void visitTick(const Domain &domain, const CallGraph &calls, const Instance &inst,
               TickCallers &callers, CallbackOrder &callbacks) {
    std::set<BlockId> active, visited;
    vector<BlockId> path;
    auto visit = [&](auto &self, BlockId id) -> void {
        path.push_back(id);
        if (!visited.insert(id).second) {
            string diagnostic;
            for (auto p : path) {
                if (!diagnostic.empty()) diagnostic += " -> ";
                diagnostic += domain.names.at(p);
            }
            throw VulException(string(active.contains(id) ? "E_TIMING: Cyclic call" : "Repeated call") +
                               " detected in logic block call graph: " + diagnostic);
        }
        active.insert(id);
        if (!isTick(id)) {
            // TestMain-initiated requests must still settle immediately.
            if (inst->module_name != "TestMain" && domain.instances.at(ownerId(id))->module_name == "TestMain")
                callbacks.collect(domain.services.at(id));
            auto [previous, inserted] = callers.emplace(id, inst->instance_id);
            if (!inserted && previous->second != inst->instance_id)
                throw VulException("Logic block '" + domain.names.at(id) + "' is called by multiple instances: '" +
                                   domain.names.at(tickId(previous->second)) + "' and '" +
                                   domain.names.at(tickId(inst->instance_id)) + "'.");
        }
        if (auto it = calls.edges.find(id); it != calls.edges.end())
            for (auto target : it->second) self(self, target);
        active.erase(id);
        path.pop_back();
    };
    visit(visit, tickId(inst->instance_id));
    callbacks.finishGroup();
}

// Pipeline services, including indirect ones, participate in conflict checks
// and callback ordering. Leave the tick caller map unchanged.
void visitStages(const Domain &domain, const CallGraph &calls,
                 const TickCallers &callers, CallbackOrder &callbacks) {
    std::set<BlockId> visited, active;
    auto visit = [&](auto &self, BlockId id) -> void {
        if (active.contains(id))
            throw VulException("Cyclic call in PIPELINE service route: " + domain.names.at(id));
        if (callers.contains(id) || !visited.insert(id).second)
            throw VulException("Repeated call to service on PIPELINE route: " + domain.names.at(id));
        if (domain.instances.at(ownerId(id))->module_name == "TestMain") {
            callbacks.collect(domain.services.at(id));
            return;
        }
        active.insert(id);
        for (auto target : calls.edges.at(id)) self(self, target);
        active.erase(id);
    };
    for (const auto &roots : calls.stages) {
        for (auto root : roots) visit(visit, root);
        callbacks.finishGroup();
    }
}
} // namespace

CallGraph buildCallGraph(const Domain &domain) {
    CallGraph calls;
    for (const auto &[id, inst] : domain.instances) {
        for (const auto &pipe : inst->pipelines) {
            std::map<int, vector<BlockId>> stages;
            for (const auto &call : pipe.calls) {
                VulErrorContextGuard guard("Resolving " + pipe.name + "." + call.name + " at " +
                                           call.location.file + ":" + std::to_string(call.location.line));
                for (auto slot : call.slots)
                    domain.resolve({id, call.name, slot, false}, stages[pipe.requests.at(call.name)]);
            }
            for (auto &[_, roots] : stages) calls.stages.push_back(std::move(roots));
        }
        const auto source = tickId(id);
        // External SV has no VUL tick body. Its declared calls still determine
        // which TestMain callbacks must wait for sim_execute and in what order.
        if (inst->definition && inst->definition->external()) {
            scanCalls(domain, source, {}, 0, {}, calls.edges[source]);
            continue;
        }
        for (const auto &tick : inst->tick_blocks) {
            scanCalls(domain, source, tick.codelines, 0, tick.codelines_debug, calls.edges[source]);
            // TestMain's externally callable services have synthetic callers.
            for (const auto &port : tick.external_requests)
                for (uint32_t idx = 0; idx < inst->requests.at(port).array_size; ++idx)
                    domain.resolve({id, port, idx, false}, calls.edges[source]);
        }
    }
    for (const auto &[id, node] : domain.services)
        scanCalls(domain, id, node.logic->codelines, node.index, node.logic->codelines_debug, calls.edges[id]);
    return calls;
}

TickCallers analyzeCalls(const Domain &domain, const CallGraph &calls, vector<ServiceCallback> &callbacks) {
    TickCallers callers;
    CallbackOrder order(callbacks);
    for (const auto &[_, inst] : domain.instances) visitTick(domain, calls, inst, callers, order);
    visitStages(domain, calls, callers, order);
    return callers;
}
} // namespace vulmodule::scheduling
