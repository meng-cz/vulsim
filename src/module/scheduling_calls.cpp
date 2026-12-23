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

#include "scheduling_signals.hpp"
#include "apiinline/utils.hpp"
#include "call_analysis.hpp"
#include "instance.hpp"
#include "elaboration/definition.hpp"
#include "errormsg.hpp"
#include "port_shape.h"
#include <algorithm>
#include <optional>
#include <set>

namespace vulmodule::scheduling {
CallbackOrder::CallbackOrder(vector<ServiceCallback> &out) : callbacks(out) {
    for (size_t i = 0; i < callbacks.size(); ++i) positions.emplace(callbacks[i].endpoint, i);
}

void CallbackOrder::collect(const ServiceEndpoint &endpoint) {
    if (auto it = positions.find(endpoint); it != positions.end()) {
        slots.push_back(it->second);
        ordered.push_back(endpoint);
    }
}

void CallbackOrder::finishGroup(bool on_execute) {
    std::sort(slots.begin(), slots.end());
    for (size_t i = 0; i < slots.size(); ++i) callbacks[slots[i]] = {ordered[i], on_execute};
    slots.clear();
    ordered.clear();
}

namespace {
// Only source facts belong to a specialization. A request on two instances
// of the same definition can lead to entirely different services.
struct CallSite {
    size_t offset;
    size_t line;
    string name;
    string coordinates;
    size_t position = offset;
};
using CallSites = vector<CallSite>;
// Empty port names denote Tick blocks, indexed by declaration order. Services
// are indexed by name and slot because IDX and IDX_DIM affect active branches.
using BodyKey = std::pair<string, size_t>;
using ModuleCalls = std::map<BodyKey, CallSites>;
using CallCache = std::unordered_map<const vulcomponent::Definition *, ModuleCalls>;

CallSites findCalls(const VulStaticModuleInstance &inst, const vector<string> &lines,
                    const string &service, uint32_t slot, bool actions) {
    using namespace vulmodule::detail;
    auto config = inst.connection_config;
    config["IDX"] = slot;
    const vector<ConfigRealValue> scalar;
    const auto &shape = service.empty() ? scalar : inst.services.at(service).port_dims;
    auto code = activeConstexprCode(lowerPortIndexDims(joinCode(lines), shape, config), config);
    CallSites result;
    if (actions) {
        // Stage ticks include generated storage.get()/setnext() calls.
        // A module REQUEST can legitimately have one of these names.
        const auto tokens = apiinline::tokenizeWithLibclang(code);
        for (size_t i = 0; i < tokens.size(); ++i) {
            const auto &name = tokens[i].spelling;
            if (!inst.requests.contains(name) && !inst.child_service_shapes.contains(name)) continue;
            if (i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "::" ||
                (tokens[i-1].spelling == "->" && !(i > 1 && tokens[i-2].spelling == "this")))) continue;
            string expression;
            int open, close;
            if (!apiinline::parseRequestCall(code, tokens, i, expression, open, close)) continue;
            const auto offset = tokens[i].start;
            const size_t line = std::count(code.begin(), code.begin()+offset, '\n');
            result.push_back({offset,line,name,std::move(expression)});
        }
        return result;
    }
    TransactionText text(std::move(code));
    auto scan = [&](const string &name) {
        for (auto &[offset, expression] : text.indices(name))
            result.push_back({offset, text.lineIndex(offset), name, std::move(expression)});
    };
    for (const auto &[name, _] : inst.requests) scan(name);
    for (const auto &[name, _] : inst.child_service_shapes) scan(name);
    return result;
}

void scanCalls(const Domain &domain, CallCache &cache, BlockId source, const vector<string> &lines,
               size_t index, const VulDebugLocs &locations, vector<BlockId> &edges, CallRoutes *routes) {
    const auto &inst = domain.instances.at(ownerId(source));
    if (inst->definition && inst->definition->body != vulcomponent::BodyKind::NativeVul) {
        const auto caller = isTick(source) ? string("tick") : domain.services.at(source).port;
        auto it = inst->definition->calls.find(caller);
        const auto begin = edges.size();
        if (it != inst->definition->calls.end())
            for (const auto &name : it->second)
                for (uint32_t i = 0; i < inst->requests.at(name).array_size; ++i)
                    domain.resolve({inst->instance_id, name, i, false}, edges);
        if (routes && edges.size() > begin)
            routes->push_back({0, {edges.begin() + begin, edges.end()}});
        return;
    }
    if (lines.empty()) return;
    // Synthetic nodes have no definition and must never share an entry.
    ModuleCalls local;
    auto &bodies = inst->definition ? cache[inst->definition.get()] : local;
    const auto *service = isTick(source) ? nullptr : &domain.services.at(source);
    const uint32_t slot = service ? service->index : 0;
    const BodyKey key{service ? service->port : "", index};
    auto [body, inserted] = bodies.try_emplace(key);
    if (inserted) body->second = findCalls(*inst, lines, key.first, slot, routes != nullptr);

    // The instance scheduler needs the same invocation order as staged
    // actions. Analyze multi-call bodies once per specialization and cache
    // the source positions only. Bind physical targets on every instance.
    CallRoutes initial;
    if (!routes && inserted && inst->definition && body->second.size() > 1) routes = &initial;
    std::multimap<size_t, BlockId> ordered;
    std::optional<VulStaticConfigLib> indexed;
    for (const auto &[offset, line, name, expression, position] : body->second) {
        string location;
        if (line < locations.size() && locations[line].valid())
            location = " at " + locations[line].file + ":" + std::to_string(locations[line].line);
        VulErrorContextGuard call_guard("Analyzing transaction call '" + name + "' in " +
                                         inst->concatInstancePath("::", true) + location);
        const bool request = inst->requests.contains(name);
        const auto &dims = request ? inst->requests.at(name).port_dims : inst->child_service_shapes.at(name);
        if (!expression.empty() && !indexed) indexed.emplace(inst->connection_config)["IDX"] = slot;
        vector<BlockId> targets;
        const auto slots = portCallSlots(dims, expression, indexed ? *indexed : inst->connection_config);
        for (auto idx : slots) {
            if (request) {
                domain.resolve({inst->instance_id, name, idx, false}, targets);
            } else {
                const auto found = domain.aliases.find({inst->instance_id, name, idx});
                if (found == domain.aliases.end()) throw VulException("Child service alias index out of range: " + name);
                domain.resolve(found->second, targets);
            }
        }
        for (auto target : targets) ordered.emplace(position, target);
        if (routes) {
            auto &route = routes->emplace_back(CallRoute{offset, std::move(targets)});
            if (!service && !inst->tick_blocks.at(index).staged_pipeline.empty()) {
                if (line < locations.size()) route.location = locations[line];
                for (auto idx : slots) route.ports.push_back(name + "[" + std::to_string(idx) + "]");
            }
        }
    }
    if (!initial.empty()) {
        ActionBody logic{inst, {key.first, uint32_t(index)}, domain.names.at(source)};
        Dependencies unused;
        InvocationOrder order;
        analyzeSignals(domain, logic, initial, unused, &order);
        for (auto &site : body->second) site.position = order.at(site.offset);
        edges.insert(edges.end(), logic.calls.begin(), logic.calls.end());
        return;
    }
    for (const auto &[_, target] : ordered) edges.push_back(target);
}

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
            if (domain.instances.at(ownerId(id))->module_name == "TestMain") {
                const auto &service = domain.services.at(id);
                callbacks.collect({service.port, service.index});
            }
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
    // TestMain requests also need their callees in evaluation order, but
    // must return before the testbench enters sim_execute().
    callbacks.finishGroup(inst->module_name != "TestMain");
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
            const auto &service = domain.services.at(id);
            callbacks.collect({service.port, service.index});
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

CallGraph buildCallGraph(const Domain &domain, ActionCalls *actions) {
    CallGraph calls;
    CallCache cache;
    for (const auto &[id, inst] : domain.instances) {
        for (size_t i = 0; i < inst->pipelines.size(); ++i) {
            const auto &pipe = inst->pipelines[i];
            std::map<int, vector<BlockId>> stages;
            for (const auto &call : pipe.calls) {
                VulErrorContextGuard guard("Resolving " + pipe.name + "." + call.name + " at " +
                                           call.location.file + ":" + std::to_string(call.location.line));
                for (auto slot : call.slots)
                    domain.resolve({id, call.name, slot, false}, stages[pipe.requests.at(call.name)]);
            }
            for (auto &[_, roots] : stages) {
                if (actions) actions->pipelines[{id, i}].push_back({0, std::move(roots)});
                else calls.stages.push_back(std::move(roots));
            }
        }
        const auto source = tickId(id);
        // External SV has no VUL tick body. Its declared calls still determine
        // which TestMain callbacks must wait for sim_execute and in what order.
        if (inst->definition && inst->definition->external()) {
            scanCalls(domain, cache, source, {}, 0, {}, calls.edges[source],
                      actions ? &actions->ticks[{id, 0}] : nullptr);
            continue;
        }
        for (size_t i = 0; i < inst->tick_blocks.size(); ++i) {
            const auto &tick = inst->tick_blocks[i];
            auto *routes = actions ? &actions->ticks[{id, i}] : nullptr;
            scanCalls(domain, cache, source, tick.codelines, i, tick.codelines_debug, calls.edges[source], routes);
            // TestMain's externally callable services have synthetic callers.
            // A pin left unbound in the harness is still a hardware driver.
            auto addPin = [&](const string &port, bool immediate) {
                for (uint32_t idx = 0; idx < inst->requests.at(port).array_size; ++idx) {
                    if (routes) {
                        routes->push_back({0, {}, immediate});
                        domain.resolve({id, port, idx, false}, routes->back().targets);
                    } else domain.resolve({id, port, idx, false}, calls.edges[source]);
                }
            };
            for (const auto &port : tick.external_requests) addPin(port, true);
            if (routes && !inst->definition && inst->module_name == "TestMain") {
                const auto &bound = tick.external_requests;
                for (const auto &[port,_] : inst->requests)
                    if (std::find(bound.begin(), bound.end(), port) == bound.end()) addPin(port, false);
            }
        }
    }
    for (const auto &[id, node] : domain.services)
        scanCalls(domain, cache, id, node.logic->codelines, node.index, node.logic->codelines_debug, calls.edges[id],
                  actions ? &actions->services[id] : nullptr);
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
