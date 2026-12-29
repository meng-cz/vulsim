// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0

#include "scheduling_signals.hpp"
#include "stage_sites.hpp"
#include "apiinline/utils.hpp"
#include <ostream>
#include "instance.hpp"
#include "instance_graph.h"
#include "elaboration/definition.hpp"
#include "errormsg.hpp"
#include <algorithm>

namespace vulmodule::scheduling {
namespace {
using Order = std::map<size_t, std::set<size_t>>;

template<class T, class Describe>
vector<T> ordered(const std::map<T, std::set<T>> &predecessors, const string &error, Describe describe) {
    std::set<T> active, done;
    vector<T> path, result;
    auto visit = [&](auto &self, const T &node) -> void {
        if (done.contains(node)) return;
        if (!active.insert(node).second) {
            string message = error + describe(node);
            for (auto i = path.rbegin(); *i != node; ++i) message += " -> " + describe(*i);
            throw VulException(message + " -> " + describe(node));
        }
        path.push_back(node);
        if (auto it = predecessors.find(node); it != predecessors.end())
            for (const auto &before : it->second) self(self, before);
        path.pop_back();
        active.erase(node);
        done.insert(node);
        result.push_back(node);
    };
    for (const auto &[node,_] : predecessors) visit(visit,node);
    return result;
}

string location(const VulDebugLoc &loc) {
    return loc.valid() ? " at " + loc.file + ":" + std::to_string(loc.line) + ":" +
                             std::to_string(std::max(1u, loc.column)) : "";
}

struct Root {
    VulScheduledAction action;
    string label;
    bool external = false;
    size_t tick = SIZE_MAX;
    vector<ServiceEndpoint> callbacks{};

    const CallRoute &pin(const ActionCalls &calls) const {
        return calls.ticks.at({action.instance,0}).at(action.index);
    }
};

// First order the bodies as they appear in each physical module's logic.
// Then project each constraint through the call tree to the action that
// executes the body synchronously. Only these roots appear in the SIM plan.
struct Planner {
    explicit Planner(const Domain &source) : domain(source) {}
    const Domain &domain;
    ActionCalls calls;
    vector<ActionBody> bodies;
    std::map<BlockId, size_t> service;
    vector<Root> roots;
    Order local, actions, wires;
    Dependencies signals;

    void addModule(const Instance &m) {
        const auto id = m->instance_id;
        const auto path = m->concatInstancePath("::", true);
        const auto first = bodies.size();
        std::map<string, size_t> older;
        const bool harness = !m->definition;
        if (!harness) {
            for (size_t i = 0; i < m->pipelines.size(); ++i)
                roots.push_back({{id,i,true}, path + "." + m->pipelines[i].name});
            const bool external = m->definition->external();
            for (size_t i = 0; i < m->tick_blocks.size() || (external && i == 0); ++i) {
                const auto index = bodies.size();
                ActionBody b{m, {"",uint32_t(i)}, path + ".tick" + std::to_string(i)};
                if (!external) {
                    const auto &tick = m->tick_blocks[i];
                    if (!tick.staged_pipeline.empty()) {
                        b.label = path + "." + tick.staged_pipeline + "." + tick.stage_name;
                        if (auto it = older.find(tick.staged_pipeline); it != older.end())
                            local[index].insert(it->second);
                        older[tick.staged_pipeline] = index;
                        // This finalizer samples the push attempt after *all*
                        // services, including negative-priority producers.
                        if (tick.stage_name == "__vul_sp_input") b.priority = INT64_MIN;
                    }
                    b.label += location(tick.declaration_loc);
                }
                b.root = roots.size();
                roots.push_back({{id,i,false}, b.label, false, index});
                analyzeSignals(domain, b, calls.ticks[{id,i}], signals);
                bodies.push_back(std::move(b));
            }
        }
        for (const auto &[name,logic] : m->serv_logic_blocks) {
            const auto count = m->services.contains(name) ? m->services.at(name).array_size : 1;
            for (uint32_t i = 0; i < count; ++i) {
                const auto slot = domain.serviceIds.at({id,name,i,true});
                ActionBody b{m, {name,i}, domain.names.at(slot), logic.priority};
                service[slot] = bodies.size();
                analyzeSignals(domain, b, calls.services[slot], signals);
                bodies.push_back(std::move(b));
            }
        }
        for (size_t i = first; i < bodies.size(); ++i) {
            auto &before = local[i];
            const auto &reader = bodies[i];
            for (size_t j = first; j < bodies.size(); ++j) {
                if (i == j) continue;
                const auto &writer = bodies[j];
                if (writer.priority > reader.priority) before.insert(j);
                for (const string &out : writer.writes) {
                    // A lower priority service may overwrite an ordinary
                    // WIRE after a higher priority reader. A stage-control
                    // value must always reach its consumer in this cycle.
                    if (writer.priority < reader.priority && !out.starts_with("__vul_sp_")) continue;
                    for (const string &in : reader.reads) {
                        if (!overlappingFields(out,in)) continue;
                        before.insert(j);
                        wires[i].insert(j);
                        signals[reader.label + "/read/" + in].insert(writer.label + "/write/" + out);
                    }
                }
            }
        }
    }

    void bindCalls() {
        for (size_t i = 0; i < roots.size(); ++i) {
            auto &r = roots[i];
            actions[i];
            size_t position = 0;
            std::set<BlockId> active;
            auto visit = [&](auto &self, BlockId target) -> void {
                auto &callee = bodies[service.at(target)];
                if (!active.insert(target).second)
                    throw VulException("E_SP_CYCLE: cyclic service call to " + callee.label + " from " + r.label);
                if (callee.root != SIZE_MAX)
                    throw VulException("E_SP_PORT: repeated service call to " + callee.label + " from " +
                                       roots[callee.root].label + " and " + r.label);
                callee.root = i;
                callee.position = ++position;
                if (!callee.instance->definition) {
                    r.callbacks.push_back(callee.key);
                } else {
                    for (auto nested : callee.calls) self(self,nested);
                }
                active.erase(target);
            };
            if (r.external) {
                for (auto target : r.pin(calls).targets)
                    visit(visit,target);
            } else if (r.action.fixed_pipeline) {
                // The existing scheduler wakes older frames before issuing
                // a new input. Within each checkpoint preserve source order.
                const auto &stages = calls.pipelines[{r.action.instance,r.action.index}];
                for (auto it = stages.rbegin(); it != stages.rend(); ++it)
                    for (auto target : it->targets) visit(visit,target);
            } else {
                for (auto target : bodies.at(r.tick).calls) visit(visit,target);
            }
        }
    }

    void project() {
        for (const auto &[i,previous] : local) {
            const auto &b = bodies[i];
            if (b.root == SIZE_MAX) continue;
            for (auto j : previous) {
                const auto &a = bodies[j];
                if (a.root == SIZE_MAX) continue;
                // Fixed-latency PIPELINE calls do not impose tick priorities.
                // A control wire they actually drive still has a consumer.
                if ((roots[a.root].action.fixed_pipeline || roots[b.root].action.fixed_pipeline) &&
                    !wires[i].contains(j)) continue;
                if (a.root == b.root) {
                    if (a.position >= b.position)
                        throw VulException("E_SP_ORDER: source order in " + roots[a.root].label +
                            " contradicts required order " + a.label + " before " + b.label);
                    continue;
                }
                actions[b.root].insert(a.root);
            }
        }
    }

    string describeRoot(size_t index) const {
        string detail = roots[index].label;
        for (const auto &b : bodies)
            if (b.root == index && !b.key.first.empty())
                detail += " calls " + b.label + " (priority=" + std::to_string(b.priority) + ")";
        return detail;
    }

    // This is advisory. A stage may intentionally poll a port or advance
    // private state while blocked. Never change call order or insert a gate.
    void effects(std::ostream &out, BlockId id, const string &path, std::set<BlockId> &seen) const {
        if (!seen.insert(id).second) return;
        const auto &callee = bodies.at(service.at(id));
        const auto &m = *callee.instance;
        const string step = path + " -> " + callee.label;
        if (!m.definition || m.definition->external()) {
            out << "W_SP_REPLAY " << step << " external callback may repeat while blocked\n";
            return;
        }
        const auto &logic = m.serv_logic_blocks.at(callee.key.first);
        const auto tokens = apiinline::tokenizeWithLibclang(apiinline::joinLines(logic.codelines));
        static const std::set<string> writes{"setnext", "resetnext", "enqnext", "deqnext",
            "pushnext", "popnext", "writenext", "write", "insertnext", "erasenext"};
        std::set<string> resources;
        for (size_t i = 2; i < tokens.size(); ++i)
            if (tokens[i-1].spelling == "." && writes.contains(tokens[i].spelling))
                resources.insert(tokens[i-2].spelling + "." + tokens[i].spelling);
        if (!resources.empty()) {
            out << "W_SP_REPLAY " << step << location(m.declaration(callee.key.first))
                << " may repeat while blocked, writes";
            for (const auto &name : resources) out << ' ' << name;
            out << '\n';
        }
        for (auto target : callee.calls) effects(out,target,step,seen);
    }

    void report(std::ostream &out, const vector<size_t> &plan, const vector<size_t> &logic) const {
        out << "[schedule] clock domain " << domain.members.front()->definitionBase() << '\n';
        size_t order = 0;
        for (auto i : plan) out << "action " << order++ << ' ' << describeRoot(i) << '\n';
        for (auto i : logic) {
            const auto &reader = bodies[i];
            const auto &m = *reader.instance;
            if (!m.definition || m.definition->external() || reader.root == SIZE_MAX) continue;
            for (const auto &field : reader.reads) {
                if (field.starts_with("__vul_sp_")) continue;
                const auto &rank = m.logic_order;
                bool before = false, after = false;
                out << "wire " << field << " reader=" << reader.label << " order=" << rank.at(reader.key)
                    << " priority=" << reader.priority << '\n';
                for (auto j : logic) {
                    const auto &writer = bodies[j];
                    if (writer.instance != reader.instance || writer.root == SIZE_MAX) continue;
                    for (const auto &dest : writer.writes) {
                        if (!overlappingFields(field, dest)) continue;
                        before |= rank.at(writer.key) <= rank.at(reader.key);
                        after |= rank.at(writer.key) > rank.at(reader.key);
                        out << "  writer=" << writer.label;
                        if (!writer.key.first.empty()) out << location(m.declaration(writer.key.first));
                        out << " order=" << rank.at(writer.key) << " priority=" << writer.priority << '\n';
                    }
                }
                if (after && !before) out << "W_WIRE_LATE " << field << " all writers follow "
                                        << reader.label << ", reader sees the default value\n";
            }
            if (!reader.key.first.empty()) continue;
            const auto &tick = m.tick_blocks.at(reader.key.second);
            if (tick.staged_pipeline.empty() || tick.stage_name == "__vul_sp_input") continue;
            const auto sites = stageStopSites(tick);
            for (size_t s = 0; s < sites.size(); ++s)
                out << "stall_site " << m.concatInstancePath("::") << "." << tick.staged_pipeline << "."
                    << tick.stage_name << " " << s+1 << location(sites[s]) << '\n';
            const auto routes = calls.ticks.find({m.instance_id,reader.key.second});
            if (routes == calls.ticks.end()) continue;
            for (const auto &pipe : m.staged_pipelines) if (pipe.name == tick.staged_pipeline)
                for (const auto &stage : pipe.stages) if (stage.name == tick.stage_name)
                    for (const auto &route : routes->second) {
                        std::set<BlockId> seen;
                        for (const auto &port : route.ports) if (stage.blocked_requests.contains(port))
                            for (auto target : route.targets)
                                effects(out,target,reader.label + " -> " + port + location(route.location),seen);
                    }
        }
    }

    void run(vector<ServiceCallback> &callbacks, std::ostream *explain, bool hardware_only) {
        buildCallGraph(domain, &calls);
        auto root = domain.members.front();
        for (const auto &m : domain.members) {
            if (!m->definition && m->module_name == "TestMain") {
                auto &pins = calls.ticks[{m->instance_id,0}];
                for (size_t i = 0; i < pins.size(); ++i)
                    roots.push_back({{m->instance_id,i,false}, "external " + domain.names.at(pins[i].targets.front()), true});
            }
            addModule(m);
        }
        bindCalls();

        // A scheduling conflict alone does not imply a combinational loop.
        // Inspect only actual signal paths before diagnosing coarser orders.
        ordered(signals, "E_SP_CYCLE: combinational cycle: ", [](const auto &s) { return s; });
        const auto logic = ordered(local, "E_SP_ORDER: cyclic local logic order: ",
                                   [&](size_t i) { return bodies[i].label; });
        for (size_t i : logic) {
            auto &b = bodies[i];
            auto &order = b.instance->logic_order;
            order.emplace(b.key, order.size());
        }
        project();
        const auto plan = ordered(actions, "E_SP_ORDER: cyclic action order: ",
                                  [&](size_t i) { return describeRoot(i); });
        const bool harness = !root->definition;
        const bool simulation = harness && !hardware_only;
        if (harness) root = ConcreteChildIndex(*root).at("top");
        // Settle each external request synchronously. The remaining actions
        // share one sim_execute() phase and follow the complete action plan.
        CallbackOrder immediate(callbacks), scheduled(callbacks);
        for (size_t i : plan) {
            const auto &r = roots[i];
            if (r.external) {
                if (simulation && r.pin(calls).immediate) for (auto j : actions.at(i)) {
                    if (!roots[j].external)
                        throw VulException("E_SP_ORDER: " + r.label + " cannot return before sim_execute(); "
                                           "it depends on " + roots[j].label);
                }
                for (const auto &endpoint : r.callbacks) immediate.collect(endpoint);
                immediate.finishGroup(false);
                continue;
            }
            root->action_order.push_back(r.action);
            for (const auto &endpoint : r.callbacks) scheduled.collect(endpoint);
        }
        scheduled.finishGroup();
        if (explain) report(*explain,plan,logic);
    }
};
} // namespace

void scheduleActions(const Domain &domain, vector<ServiceCallback> &callbacks,
                     std::ostream *explain, bool hardware_only) {
    Planner{domain}.run(callbacks, explain, hardware_only);
}

} // namespace vulmodule::scheduling
