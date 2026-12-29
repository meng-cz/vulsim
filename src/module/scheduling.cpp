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
#include "instance_graph.h"
#include <algorithm>
#include <deque>
#include <set>

namespace vulmodule::scheduling {
namespace {
void indexConnections(Domain &domain, const Instance &inst) {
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
        // Whole ports pair in row-major order. Preserve the original broadcast order.
        auto link = [&](uint32_t from, uint32_t to) {
            domain.outgoing[{source->instance_id, conn.req_name, from, service}].push_back(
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
        domain.aliases[{inst->instance_id, use.alias_name, use.alias_index}] =
            {child->instance_id, use.service_name, use.service_port_index, true};
    }
}

void indexServices(Domain &domain, const Instance &inst) {
    const string path = inst->concatInstancePath("::", true);
    domain.names[tickId(inst->instance_id)] = path + ".<tick>";
    uint32_t block = 1;
    for (const auto &[name, logic] : inst->serv_logic_blocks) {
        auto decl = inst->services.find(name);
        const uint32_t count = decl == inst->services.end() ? 1 : decl->second.array_size;
        for (uint32_t idx = 0; idx < count; ++idx) {
            const BlockId id = tickId(inst->instance_id) | block++;
            domain.serviceIds[{inst->instance_id, name, idx, true}] = id;
            domain.services[id] = {name, idx, &logic};
            if (logic.with_priority) domain.priorities[inst->instance_id].push_back(id);
            domain.names[id] = path + "." + name + (count > 1 ? "[" + std::to_string(idx) + "]" : "");
        }
    }
}
} // namespace

Domain indexDomain(const Instance &root) {
    Domain domain;
    domain.members.push_back(root);
    for (size_t i = 0; i < domain.members.size(); ++i) {
        const auto inst = domain.members[i]; // Adding children may reallocate members.
        domain.instances[inst->instance_id] = inst;
        for (const auto &child : inst->children) {
            // Explicit boundaries split graphs even if they select the same clock.
            if (child->clockBoundary()) domain.boundaries.push_back(child);
            else domain.members.push_back(child);
        }
        indexConnections(domain, inst);
        indexServices(domain, inst);
    }
    return domain;
}

void Domain::resolve(const Endpoint &start, vector<BlockId> &targets) const {
    std::set<Endpoint> path;
    auto follow = [&](auto &self, const Endpoint &port) -> void {
        if (auto found = serviceIds.find(port); found != serviceIds.end()) {
            targets.push_back(found->second);
            return;
        }
        const auto edges = outgoing.find(port);
        if (edges == outgoing.end() || !path.insert(port).second) {
            const auto &inst = instances.at(port.instance);
            const string reason = edges == outgoing.end() ? "No connected service found for " :
                                                           "Cyclic transaction forwarding at ";
            throw VulException(reason + inst->concatInstancePath("::", true) + "." + port.name +
                               "[" + std::to_string(port.index) + "]");
        }
        for (const auto &dest : edges->second) self(self, dest);
        path.erase(port);
    };
    follow(follow, start);
}

static void setupLocalSequence(const Instance &top, vector<ServiceCallback> &callbacks,
                               std::deque<Instance> &roots, std::ostream *explain, bool hardware_only) {
    VulErrorContextGuard top_guard("Setting up update sequence for instance '" + top->definitionBase() + "'");
    const auto domain = indexDomain(top);
    roots.insert(roots.end(), domain.boundaries.begin(), domain.boundaries.end());
    for (const auto &inst : domain.members)
        if (std::any_of(inst->tick_blocks.begin(), inst->tick_blocks.end(),
                        [](const auto &tick) { return !tick.staged_pipeline.empty(); })) {
            scheduleActions(domain, callbacks, explain, hardware_only);
            return;
        }
    if (hardware_only) return; // Stages are in another clock domain.
    const auto callers = analyzeCalls(domain, buildCallGraph(domain), callbacks);

    VulErrorContextGuard order_guard("Determining instance update order");
    const auto orders = projectEdges(domain, priorityEdges(domain, callers));
    for (const auto &member : domain.members)
        member->update_seq = sortUpdates(member, orders, domain, callers);
}
} // namespace vulmodule::scheduling

void setupUpdateSequence(shared_ptr<VulStaticModuleInstance> &top, vector<ServiceCallback> &callbacks,
                         std::ostream *explain, bool hardware_only) {
    using namespace vulmodule::scheduling;
    std::deque<Instance> roots;
    setupLocalSequence(top, callbacks, roots, explain, hardware_only);
    // Only the synthetic top has TestMain callbacks. A clocked subtree can
    // still have private transactions, priority constraints and pipelines.
    vector<ServiceCallback> no_callbacks;
    while (!roots.empty()) {
        auto root = std::move(roots.front());
        roots.pop_front();
        if (root->children.empty() && std::none_of(root->tick_blocks.begin(), root->tick_blocks.end(),
                [](const auto &tick) { return !tick.staged_pipeline.empty(); })) {
            root->update_seq = {root->instance_id};
            continue;
        }
        setupLocalSequence(root, no_callbacks, roots, explain, false);
    }
}
