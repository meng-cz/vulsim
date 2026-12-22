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
#include "instance.hpp"
#include "errormsg.hpp"
#include <algorithm>
#include <functional>
#include <queue>

namespace vulmodule::scheduling {
namespace {
using PriorityGroups = std::map<int32_t, vector<VulInstanceID>>;

void addConstraints(PriorityGroups &groups, OrderGraph &edges) {
    std::unordered_set<VulInstanceID> seen;
    vector<VulInstanceID> higher;
    for (auto it = groups.rbegin(); it != groups.rend(); ++it) {
        auto &group = it->second;
        std::sort(group.begin(), group.end());
        group.erase(std::unique(group.begin(), group.end()), group.end());
        // A caller may appear in more than one group. Keep all cross-group
        // constraints except self edges, including those that reveal cycles.
        for (auto from : higher) {
            auto &out = edges[from];
            for (auto to : group)
                if (from != to) out.insert(to);
        }
        for (auto id : group)
            if (seen.insert(id).second) higher.push_back(id);
    }
}

struct Projection {
    VulInstanceID ancestor, from, to;
};

Projection projectEdge(Instance from, Instance to) {
    const auto from_id = from->instance_id;
    const auto to_id = to->instance_id;
    auto from_depth = from->instance_path.size();
    auto to_depth = to->instance_path.size();
    // The last ID before each climb is the LCA's direct child. An endpoint
    // already at the LCA retains its own ID for its local tick.
    auto left = from_id;
    auto right = to_id;
    while (from_depth > to_depth) {
        left = from->instance_id;
        from = from->requireParent();
        --from_depth;
    }
    while (to_depth > from_depth) {
        right = to->instance_id;
        to = to->requireParent();
        --to_depth;
    }
    while (from && to && from != to) {
        left = from->instance_id;
        right = to->instance_id;
        from = from->parent.lock();
        to = to->parent.lock();
    }
    if (!from || !to)
        throw VulException("Cannot find common ancestor for instance IDs " +
                           std::to_string(from_id) + " and " + std::to_string(to_id));
    return {from->instance_id, left, right};
}

using InDegree = std::unordered_map<VulInstanceID, size_t>;

[[noreturn]] void reportCycle(const Instance &instance, const vector<VulInstanceID> &nodes,
                              const InDegree &indegree, const Domain &domain, const TickCallers &callers) {
    std::unordered_set<VulInstanceID> blocked;
    string diagnostic = "Cyclic update constraints found in instance update order graph at " +
                        instance->concatInstancePath("::", true) + ":";
    for (auto id : nodes) {
        if (indegree.at(id) == 0) continue;
        blocked.insert(id);
        diagnostic += " " + domain.instances.at(id)->concatInstancePath("::", true);
    }
    vector<string> calls;
    for (const auto &[id, node] : domain.services) {
        auto caller = callers.find(id);
        if (!node.logic->with_priority || caller == callers.end()) continue;
        auto projected = domain.instances.at(caller->second);
        while (projected && projected != instance) {
            auto parent = projected->parent.lock();
            if (parent == instance) break;
            projected = std::move(parent);
        }
        if (!projected || !blocked.contains(projected->instance_id)) continue;
        calls.push_back(domain.names.at(tickId(caller->second)) + " -> " + domain.names.at(id)
                        + " (priority=" + std::to_string(node.logic->priority) + ")");
    }
    std::sort(calls.begin(), calls.end());
    for (const auto &call : calls) diagnostic += "\n  " + call;
    throw VulException(diagnostic);
}
} // namespace

OrderGraph priorityEdges(const Domain &domain, const TickCallers &callers) {
    OrderGraph edges;
    for (const auto &inst : domain.members) {
        const auto id = inst->instance_id;
        auto priority = domain.priorities.find(id);
        if (priority == domain.priorities.end()) continue;
        PriorityGroups groups;
        groups[0].push_back(id); // The local tick has priority zero.
        VulErrorContextGuard guard("Processing instance '" + inst->concatInstancePath("::", true) +
                                   "' (IID: " + std::to_string(id) + ") for update order");
        for (auto service : priority->second) {
            auto caller = callers.find(service);
            if (caller == callers.end()) continue;
            if (caller->second == id)
                throw VulException("Logic block '" + domain.names.at(service) + "' is called by its own tick block.");
            groups[domain.services.at(service).logic->priority].push_back(caller->second);
        }
        addConstraints(groups, edges);
    }
    return edges;
}

LocalOrders projectEdges(const Domain &domain, const OrderGraph &edges) {
    auto lookup = [&](VulInstanceID id) -> const Instance & {
        auto it = domain.instances.find(id);
        if (it == domain.instances.end())
            throw VulException("Instance ID " + std::to_string(id) + " not found in instance_id_map");
        return it->second;
    };
    LocalOrders orders;
    for (const auto &[from, targets] : edges) {
        const auto &source = lookup(from);
        for (auto to : targets) {
            auto [ancestor, left, right] = projectEdge(source, lookup(to));
            if (left != right) orders[ancestor][left].insert(right);
        }
    }
    return orders;
}

vector<VulInstanceID> sortUpdates(const Instance &instance, const LocalOrders &orders,
                                  const Domain &domain, const TickCallers &callers) {
    vector<VulInstanceID> nodes{instance->instance_id};
    for (const auto &child : instance->children)
        if (!child->clockBoundary()) nodes.push_back(child->instance_id);
    if (nodes.size() == 1) return nodes;

    const auto order = orders.find(instance->instance_id);
    if (order == orders.end()) {
        std::sort(nodes.begin(), nodes.end());
        return nodes;
    }
    const auto &edges = order->second;
    InDegree indegree;
    indegree.reserve(nodes.size());
    for (auto id : nodes) indegree.emplace(id, 0);
    auto successors = [&](VulInstanceID from, auto visit) {
        auto it = edges.find(from);
        if (it == edges.end()) return;
        for (auto to : it->second) {
            auto dest = indegree.find(to);
            if (to != from && dest != indegree.end()) visit(to, dest->second);
        }
    };
    for (auto id : nodes)
        successors(id, [](VulInstanceID, size_t &count) { ++count; });

    // The smallest ready ID wins at every step, including newly freed nodes.
    std::priority_queue<VulInstanceID, vector<VulInstanceID>, std::greater<VulInstanceID>> ready;
    for (const auto &[id, count] : indegree)
        if (count == 0) ready.push(id);
    vector<VulInstanceID> result;
    result.reserve(nodes.size());
    while (!ready.empty()) {
        const auto from = ready.top();
        ready.pop();
        result.push_back(from);
        successors(from, [&](VulInstanceID to, size_t &count) {
            if (--count == 0) ready.push(to);
        });
    }
    if (result.size() != nodes.size()) reportCycle(instance, nodes, indegree, domain, callers);
    return result;
}
} // namespace vulmodule::scheduling
