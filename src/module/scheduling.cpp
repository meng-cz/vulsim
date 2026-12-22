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
#include "port_shape.h"
#include "instance_graph.h"
#include "toposort.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <set>

using namespace vulmodule::detail;

namespace {
using Instance = shared_ptr<VulStaticModuleInstance>;

// An explicit boundary starts its own transaction graph, even if it selects
// the same physical clock as the parent. Only the local tick and inherited
// children can be constrained by a service priority inside this graph.
void setupLocalSequence(const Instance &top, vector<ServiceCallback> &callbacks,
                        std::deque<Instance> &roots) {
    VulErrorContextGuard top_guard("Setting up update sequence for instance '" + top->simClassName() + "'");
    unordered_map<VulInstanceID, shared_ptr<VulStaticModuleInstance>> instance_id_map;
    vector<Instance> members{top};
    struct ServiceNode { string port; uint32_t index; const VulLogicBlock *logic; };
    unordered_map<uint64_t, ServiceNode> service_nodes;
    unordered_map<uint64_t, string> node_names;
    // Index physical endpoints once. Keep the original fanout order for broadcasts.
    struct Endpoint {
        VulInstanceID instance;
        string name;
        uint32_t index;
        bool service;
        auto operator<=>(const Endpoint &) const = default;
    };
    std::map<Endpoint, vector<Endpoint>> outgoing;
    std::map<std::tuple<VulInstanceID, string, uint32_t>, Endpoint> aliases;
    unordered_map<VulInstanceID, vector<uint64_t>> priority_services;
    std::map<Endpoint, uint64_t> endpoint_ids;
    for (size_t i = 0; i < members.size(); ++i) {
        const auto inst = members[i]; // appending children can reallocate members
        instance_id_map[inst->instance_id] = inst;
        for (const auto &child : inst->children) {
            if (child->clockBoundary()) roots.push_back(child);
            else members.push_back(child);
        }
        const ConcreteChildIndex children(*inst);
        auto localChild = [&](const string &name) -> const Instance & {
            const auto &child = children.at(name);
            if (child->clockBoundary())
                throw VulException("Transaction crosses a clock boundary at " + child->concatInstancePath("::", true));
            return child;
        };
        for (const auto &conn : inst->concrete_connections) {
            const bool service = conn.req_instance.empty();
            const auto &source = service ? inst : localChild(conn.req_instance);
            const auto &dest = conn.serv_instance.empty() ? inst : localChild(conn.serv_instance);
            const bool dest_service = !conn.serv_instance.empty() || !inst->requests.contains(conn.serv_name);
            // Wildcards already identify both slots. A whole-port connection
            // pairs equally shaped ports in row-major order.
            auto link = [&](uint32_t from, uint32_t to) {
                outgoing[{source->instance_id, conn.req_name, from, service}].push_back(
                    {dest->instance_id, conn.serv_name, to, dest_service});
            };
            if (conn.req_port_index >= 0) {
                link(conn.req_port_index, conn.serv_port_index);
            } else {
                const auto &ports = service ? source->services : source->requests;
                const auto count = ports.at(conn.req_name).array_size;
                for (uint32_t idx = 0; idx < count; ++idx) link(idx, idx);
            }
        }
        for (const auto &use : inst->child_service_uses) {
            const auto &child = localChild(use.instance_name);
            aliases[{inst->instance_id, use.alias_name, use.alias_index}] =
                {child->instance_id, use.service_name, use.service_port_index, true};
        }
        const string path = inst->concatInstancePath("::", true);
        node_names[uint64_t(inst->instance_id) << 32] = path + ".<tick>";
        uint32_t block = 1;
        for (const auto &[name, logic] : inst->serv_logic_blocks) {
            auto decl = inst->services.find(name);
            const uint32_t count = decl == inst->services.end() ? 1 : decl->second.array_size;
            for (uint32_t idx = 0; idx < count; ++idx) {
                const uint64_t id = (uint64_t(inst->instance_id) << 32) | block++;
                endpoint_ids[{inst->instance_id, name, idx, true}] = id;
                service_nodes[id] = {name, idx, &logic};
                if (logic.with_priority) priority_services[inst->instance_id].push_back(id);
                node_names[id] = path + "." + name + (count > 1 ? "[" + std::to_string(idx) + "]" : "");
            }
        }
    }
    auto debug_lb_name_by_id = [&](uint64_t id) { return node_names.at(id); };
    auto resolve = [&](const Endpoint &start, vector<uint64_t> &targets) {
        std::set<Endpoint> path;
        auto follow = [&](auto &self, const Endpoint &port) -> void {
            if (auto found = endpoint_ids.find(port); found != endpoint_ids.end()) {
                targets.push_back(found->second);
                return;
            }
            const auto edges = outgoing.find(port);
            if (edges == outgoing.end() || !path.insert(port).second) {
                const auto &inst = instance_id_map.at(port.instance);
                const string reason = edges == outgoing.end() ? "No connected service found for " :
                                                               "Cyclic transaction forwarding at ";
                throw VulException(reason + inst->concatInstancePath("::", true) + "." + port.name +
                                   "[" + std::to_string(port.index) + "]");
            }
            for (const auto &dest : edges->second) self(self, dest);
            path.erase(port);
        };
        follow(follow, start);
    };
    unordered_map<uint64_t, vector<uint64_t>> logic_block_call_graph;
    vector<vector<uint64_t>> stage_roots;
    auto scan = [&](const shared_ptr<VulStaticModuleInstance> &inst, uint64_t source,
                    const vector<string> &lines, uint32_t slot, const VulDebugLocs &locations) {
        if (inst->definition && inst->definition->body != vulcomponent::BodyKind::NativeVul) {
            auto &edges = logic_block_call_graph[source];
            const auto caller = (source & 0xFFFFFFFF) ? service_nodes.at(source).port : string("tick");
            auto it = inst->definition->calls.find(caller);
            if (it != inst->definition->calls.end())
                for (const auto &name : it->second)
                    for (uint32_t i = 0; i < inst->requests.at(name).array_size; ++i)
                        resolve({inst->instance_id,name,i,false},edges);
            return;
        }
        // Expand ports in lexical call order, independent of hash map iteration.
        std::multimap<size_t, uint64_t> ordered;
        auto config = inst->connection_config;
        config["IDX"] = slot;
        vector<ConfigRealValue> service_shape;
        if (source & 0xFFFFFFFF) service_shape = inst->services.at(service_nodes.at(source).port).port_dims;
        const string text = activeConstexprCode(lowerPortIndexDims(joinCode(lines), service_shape, config), config);
        vector<string> names;
        for (const auto &[name, _] : inst->requests) names.push_back(name);
        for (const auto &[name, _] : inst->child_service_shapes) names.push_back(name);
        for (const auto &name : names) {
            for (const auto &[offset, expression] : transactionCallIndices(text, name)) {
                const size_t line_index = std::count(text.begin(), text.begin() + offset, '\n');
                string location;
                if (line_index < locations.size() && locations[line_index].valid())
                    location = " at " + locations[line_index].file + ":" + std::to_string(locations[line_index].line);
                VulErrorContextGuard call_guard("Analyzing transaction call '" + name + "' in " + inst->concatInstancePath("::", true) + location);
                auto dims = inst->requests.contains(name) ? inst->requests.at(name).port_dims : inst->child_service_shapes.at(name);
                vector<uint64_t> targets;
                for (auto idx : portCallSlots(dims, expression, config)) {
                    if (inst->requests.contains(name)) {
                        resolve({inst->instance_id, name, idx, false}, targets);
                    } else {
                        const auto found = aliases.find({inst->instance_id, name, idx});
                        if (found == aliases.end()) throw VulException("Child service alias index out of range: " + name);
                        resolve(found->second, targets);
                    }
                }
                for (auto target : targets) ordered.emplace(offset, target);
            }
        }
        auto &edges = logic_block_call_graph[source];
        for (const auto &[_, target] : ordered) edges.push_back(target);
    };
    for (const auto &[id, inst] : instance_id_map) {
        for (const auto &pipe : inst->pipelines) {
            std::map<int, vector<uint64_t>> stages;
            for (const auto &call : pipe.calls) {
                VulErrorContextGuard guard("Resolving " + pipe.name + "." + call.name + " at " +
                                           call.location.file + ":" + std::to_string(call.location.line));
                for (auto slot : call.slots) {
                    resolve({id, call.name, slot, false}, stages[pipe.requests.at(call.name)]);
                }
            }
            // A pipeline is not a tick caller. Keep its roots separate so a
            // service priority cannot constrain the pipeline or its owner.
            for (auto &[_, roots] : stages) stage_roots.push_back(std::move(roots));
        }
        const uint64_t source = uint64_t(id) << 32;
        // External SV has no VUL tick body. Its declared calls still determine
        // which TestMain callbacks must wait for sim_execute and in what order.
        if (inst->definition && inst->definition->external()) {
            scan(inst, source, {}, 0, {});
            continue;
        }
        for (const auto &tick : inst->tick_blocks) {
            scan(inst, source, tick.codelines, 0, tick.codelines_debug);
            // TestMain's externally callable services have synthetic callers.
            for (const auto &port : tick.external_requests) {
                for (uint32_t idx = 0; idx < inst->requests.at(port).array_size; ++idx) {
                    resolve({id, port, idx, false}, logic_block_call_graph[source]);
                }
            }
        }
    }
    for (const auto &[id, node] : service_nodes)
        scan(instance_id_map.at(id >> 32), id, node.logic->codelines, node.index, node.logic->codelines_debug);
    // Reuse the caller's slots in TestMain declaration order. Within a
    // tick or pipeline stage, the callee order follows the hardware calls:
    // a response may determine whether the next callback is even valid.
    std::map<ServiceEndpoint, size_t> callback_slots;
    for (size_t i = 0; i < callbacks.size(); ++i) callback_slots.emplace(callbacks[i].endpoint, i);
    vector<size_t> slots;
    vector<ServiceEndpoint> ordered;
    auto collectCallback = [&](uint64_t id) {
        const auto &node = service_nodes.at(id);
        ServiceEndpoint endpoint{node.port, node.index};
        if (auto it = callback_slots.find(endpoint); it != callback_slots.end()) {
            slots.push_back(it->second);
            ordered.push_back(endpoint);
        }
    };
    auto finishCallbacks = [&]() {
        std::sort(slots.begin(), slots.end());
        for (size_t i = 0; i < slots.size(); ++i) callbacks[slots[i]] = {ordered[i], true};
        slots.clear();
        ordered.clear();
    };
    unordered_map<uint64_t, VulInstanceID> logic_block_id_to_instance_id;
    for (const auto &[instid, inst] : instance_id_map) {
        std::set<uint64_t> active, visited;
        vector<uint64_t> path;
        std::function<void(uint64_t)> visit = [&](uint64_t id) {
            path.push_back(id);
            if (active.contains(id) || visited.contains(id)) {
                string diagnostic;
                for (auto p : path) { if (!diagnostic.empty()) diagnostic += " -> "; diagnostic += debug_lb_name_by_id(p); }
                throw VulException(string(active.contains(id) ? "E_TIMING: Cyclic call" : "Repeated call") + " detected in logic block call graph: " + diagnostic);
            }
            active.insert(id); visited.insert(id);
            if ((id & 0xFFFFFFFF) != 0) {
                // TestMain-initiated requests must still settle immediately.
                if (inst->module_name != "TestMain" && instance_id_map.at(id >> 32)->module_name == "TestMain")
                    collectCallback(id);
                auto [previous, inserted] = logic_block_id_to_instance_id.emplace(id, instid);
                if (!inserted && previous->second != instid)
                    throw VulException("Logic block '" + debug_lb_name_by_id(id) + "' is called by multiple instances: '" + debug_lb_name_by_id(uint64_t(previous->second) << 32) + "' and '" + debug_lb_name_by_id(uint64_t(instid) << 32) + "'.");
            }
            for (auto target : logic_block_call_graph[id]) visit(target);
            active.erase(id); path.pop_back();
        };
        visit(uint64_t(instid) << 32);
        finishCallbacks();
    }

    // Validate pipeline routes and order their same-stage TestMain callbacks
    // without registering any of these services as sources of update edges.
    // This includes indirect calls through intermediate SERVICE bodies.
    std::set<uint64_t> pipeline_services, active_services;
    for (const auto &roots : stage_roots) {
        std::function<void(uint64_t)> collect = [&](uint64_t id) {
            if (active_services.contains(id))
                throw VulException("Cyclic call in PIPELINE service route: " + debug_lb_name_by_id(id));
            if (logic_block_id_to_instance_id.contains(id) || !pipeline_services.insert(id).second)
                throw VulException("Repeated call to service on PIPELINE route: " + debug_lb_name_by_id(id));
            if (instance_id_map.at(id >> 32)->module_name == "TestMain") {
                collectCallback(id);
                return;
            }
            active_services.insert(id);
            for (auto target : logic_block_call_graph.at(id)) collect(target);
            active_services.erase(id);
        };
        for (auto root : roots) collect(root);
        finishCallbacks();
    }

    VulErrorContextGuard order_guard("Determining instance update order");

    unordered_map<VulInstanceID, unordered_set<VulInstanceID>> instance_order_graph;
    for (const auto &cur_inst : members) {
        VulInstanceID cur_inst_id = cur_inst->instance_id;
        if (!priority_services.contains(cur_inst_id)) continue;
        map<int32_t, vector<VulInstanceID>> priority_to_callee_instances;
        priority_to_callee_instances[0].push_back(cur_inst_id); // tick block has default priority 0

        VulErrorContextGuard inst_guard("Processing instance '" + cur_inst->concatInstancePath("::", true) + "' (IID: " + std::to_string(cur_inst_id) + ") for update order");

        for (const auto lb_id : priority_services[cur_inst_id]) {
            const auto &serv_lb = *service_nodes.at(lb_id).logic;
            auto caller = logic_block_id_to_instance_id.find(lb_id);
            if (caller == logic_block_id_to_instance_id.end()) continue;
            const auto caller_id = caller->second;
            if (caller_id == cur_inst_id)
                throw VulException("Logic block '" + debug_lb_name_by_id(lb_id) + "' is called by its own tick block.");
            priority_to_callee_instances[serv_lb.priority].push_back(caller_id);
        }

        unordered_set<VulInstanceID> higher_priority_instance_set;
        vector<VulInstanceID> higher_priority_instances;
        for (auto prio_it = priority_to_callee_instances.rbegin(); prio_it != priority_to_callee_instances.rend(); ++prio_it) {
            auto &same_priority_instances = prio_it->second;
            if (same_priority_instances.empty()) {
                continue;
            }
            std::sort(same_priority_instances.begin(), same_priority_instances.end());
            same_priority_instances.erase(std::unique(same_priority_instances.begin(), same_priority_instances.end()), same_priority_instances.end());

            if (!higher_priority_instances.empty()) {
                for (VulInstanceID from_inst_id : higher_priority_instances) {
                    auto &out_edges = instance_order_graph[from_inst_id];
                    for (VulInstanceID to_inst_id : same_priority_instances) {
                        if (from_inst_id != to_inst_id) {
                            out_edges.insert(to_inst_id);
                        }
                    }
                }
            }

            for (VulInstanceID inst_id : same_priority_instances) {
                if (higher_priority_instance_set.insert(inst_id).second) {
                    higher_priority_instances.push_back(inst_id);
                }
            }
        }
    }

    unordered_map<VulInstanceID, unordered_map<VulInstanceID, unordered_set<VulInstanceID>>> child_instance_order_graph; // instance_id -> child_instance_id -> set of child_instance_id that should be updated after this child_instance_id
    for (const auto &entry : instance_order_graph) {
        const auto &former_inst_id = entry.first;
        const auto &latter_inst_ids = entry.second;
        auto former_inst_iter = instance_id_map.find(former_inst_id);
        if (former_inst_iter == instance_id_map.end()) {
            throw VulException("Instance ID " + std::to_string(former_inst_id) + " not found in instance_id_map");
        }
        shared_ptr<VulStaticModuleInstance> former_inst_ptr = former_inst_iter->second;
        for (const auto &latter_inst_id : latter_inst_ids) {
            auto latter_inst_iter = instance_id_map.find(latter_inst_id);
            if (latter_inst_iter == instance_id_map.end()) {
                throw VulException("Instance ID " + std::to_string(latter_inst_id) + " not found in instance_id_map");
            }
            shared_ptr<VulStaticModuleInstance> latter_inst_ptr = latter_inst_iter->second;

            size_t former_depth = former_inst_ptr->instance_path.size();
            size_t latter_depth = latter_inst_ptr->instance_path.size();
            shared_ptr<VulStaticModuleInstance> former_ancestor = former_inst_ptr;
            shared_ptr<VulStaticModuleInstance> latter_ancestor = latter_inst_ptr;
            VulInstanceID former_last_id = former_inst_id;
            VulInstanceID latter_last_id = latter_inst_id;

            while (former_depth > latter_depth) {
                former_last_id = former_ancestor->instance_id;
                former_ancestor = former_ancestor->parent;
                --former_depth;
            }
            while (latter_depth > former_depth) {
                latter_last_id = latter_ancestor->instance_id;
                latter_ancestor = latter_ancestor->parent;
                --latter_depth;
            }
            while (former_ancestor.get() != latter_ancestor.get()) {
                if (former_ancestor == nullptr || latter_ancestor == nullptr) {
                    throw VulException("Cannot find common ancestor for instance IDs " + std::to_string(former_inst_id) + " and " + std::to_string(latter_inst_id));
                }
                former_last_id = former_ancestor->instance_id;
                latter_last_id = latter_ancestor->instance_id;
                former_ancestor = former_ancestor->parent;
                latter_ancestor = latter_ancestor->parent;
            }
            if (former_ancestor == nullptr) {
                throw VulException("Cannot find common ancestor for instance IDs " + std::to_string(former_inst_id) + " and " + std::to_string(latter_inst_id));
            }

            shared_ptr<VulStaticModuleInstance> common_ancestor = former_ancestor;
            // An endpoint equal to the LCA denotes that ancestor's local tick.
            // Otherwise it denotes the direct child subtree containing the endpoint.
            auto update_node = [&](shared_ptr<VulStaticModuleInstance> endpoint) {
                if (endpoint == common_ancestor) return endpoint->instance_id;
                while (endpoint->parent != common_ancestor) endpoint = endpoint->parent;
                return endpoint->instance_id;
            };
            former_last_id = update_node(former_inst_ptr);
            latter_last_id = update_node(latter_inst_ptr);
            if (former_last_id != latter_last_id) {
                child_instance_order_graph[common_ancestor->instance_id][former_last_id].insert(latter_last_id);
            }
        }
    }

    for (const auto &cur_inst : members) {
        const VulInstanceID cur_inst_id = cur_inst->instance_id;
        vector<VulInstanceID> update_nodes{cur_inst_id}; // self ID represents local tick
        for (const auto &child : cur_inst->children)
            if (!child->clockBoundary()) update_nodes.push_back(child->instance_id);
        if (update_nodes.size() == 1) {
            cur_inst->update_seq = std::move(update_nodes);
            continue;
        }

        unordered_map<VulInstanceID, int32_t> indegree;
        indegree.reserve(update_nodes.size() * 2);
        for (VulInstanceID node_id : update_nodes) {
            indegree.emplace(node_id, 0);
        }

        unordered_map<VulInstanceID, vector<VulInstanceID>> adj;
        auto order_it = child_instance_order_graph.find(cur_inst_id);
        if (order_it != child_instance_order_graph.end()) {
            adj.reserve(order_it->second.size());
            for (const auto &from_entry : order_it->second) {
                VulInstanceID from_id = from_entry.first;
                if (indegree.find(from_id) == indegree.end()) {
                    continue;
                }
                auto &out_edges = adj[from_id];
                out_edges.reserve(from_entry.second.size());
                for (VulInstanceID to_id : from_entry.second) {
                    auto indeg_it = indegree.find(to_id);
                    if (indeg_it == indegree.end() || to_id == from_id) {
                        continue;
                    }
                    out_edges.push_back(to_id);
                    indeg_it->second += 1;
                }
            }
        }

        std::priority_queue<VulInstanceID, vector<VulInstanceID>, std::greater<VulInstanceID>> ready;
        for (const auto &entry : indegree) {
            if (entry.second == 0) {
                ready.push(entry.first);
            }
        }

        cur_inst->update_seq.clear();
        cur_inst->update_seq.reserve(update_nodes.size());

        while (!ready.empty()) {
            VulInstanceID from_id = ready.top();
            ready.pop();
            cur_inst->update_seq.push_back(from_id);

            auto adj_it = adj.find(from_id);
            if (adj_it == adj.end()) {
                continue;
            }
            for (VulInstanceID to_id : adj_it->second) {
                auto indeg_it = indegree.find(to_id);
                if (indeg_it == indegree.end()) {
                    continue;
                }
                indeg_it->second -= 1;
                if (indeg_it->second == 0) {
                    ready.push(to_id);
                }
            }
        }

        if (cur_inst->update_seq.size() != update_nodes.size()) {
            std::set<VulInstanceID> blocked;
            string diagnostic = "Cyclic update constraints found in instance update order graph at " + cur_inst->concatInstancePath("::", true) + ":";
            for (auto id : update_nodes) if (indegree.at(id) > 0) {
                blocked.insert(id);
                diagnostic += " " + instance_id_map.at(id)->concatInstancePath("::", true);
            }
            vector<string> calls;
            for (const auto &[id, node] : service_nodes) {
                auto caller = logic_block_id_to_instance_id.find(id);
                if (!node.logic->with_priority || caller == logic_block_id_to_instance_id.end()) continue;
                auto projected = instance_id_map.at(caller->second);
                while (projected && projected != cur_inst && projected->parent != cur_inst) projected = projected->parent;
                if (!projected || !blocked.contains(projected->instance_id)) continue;
                calls.push_back(debug_lb_name_by_id(uint64_t(caller->second) << 32) + " -> " + debug_lb_name_by_id(id)
                    + " (priority=" + std::to_string(node.logic->priority) + ")");
            }
            std::sort(calls.begin(), calls.end());
            for (const auto &call : calls) diagnostic += "\n  " + call;
            throw VulException(diagnostic);
        }
    }
}
} // namespace

void setupUpdateSequence(shared_ptr<VulStaticModuleInstance> &top, vector<ServiceCallback> &callbacks) {
    std::deque<Instance> roots;
    setupLocalSequence(top, callbacks, roots);
    // Only the synthetic top has TestMain callbacks. A clocked subtree can
    // still have private transactions, priority constraints and pipelines.
    vector<ServiceCallback> no_callbacks;
    while (!roots.empty()) {
        auto root = std::move(roots.front());
        roots.pop_front();
        if (root->children.empty()) {
            root->update_seq = {root->instance_id};
            continue;
        }
        setupLocalSequence(root, no_callbacks, roots);
    }
}
