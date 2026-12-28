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
#include "resources.hpp"
#include "schedule.hpp"
#include "staged.hpp"
#include "transactions.hpp"
#include "types/binding.hpp"
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace vulcomponent {
struct Selection;
struct Definition;
}

struct VulStaticInstanceDecl {
    vulir::SourceRef source;
    VulArguments arguments;
    std::shared_ptr<const VulElementBinding> element_binding;
    uint32_t clock_phase = 0;
    string clock_domain;
    uint32_t clock_div = 1;
    InstanceName        name;
    ModuleName          module_name;
    vector<ConfigRealValue> array_dims;
    std::map<uint32_t, string> coordinate_bindings;
};

struct VulStaticChildServiceUse {
    ReqServName alias_name;
    InstanceName instance_name;
    ReqServName service_name;
    bool alias_indexed = false;
    ConfigRealValue alias_index = 0;
    uint32_t service_port_index = 0;
};

struct VulStaticChildQueryUse {
    ReqServName alias_name;
    InstanceName instance_name;
    ReqServName query_name;
    VulStaticTypeSignature ret_type;
    vector<ConfigRealValue> return_dims;
    ConfigRealValue alias_index = 0;
};

string concreteInstanceName(const string &name, const vector<ConfigRealValue> &indices);

struct VulStaticModuleInstance {
    vulir::SourceRef declarationSource, definitionSource;
    std::map<string,vulir::SourceRef> portSources;
    VulBindings bindings;
    uint32_t clock_phase = 0;
    string clock_domain;
    uint32_t clock_id = 0;
    shared_ptr<const VulClockPlan> clock_plan;
    map<string, VulQueueClocks> queue_clocks;
    std::set<string> clock_wires; // descendant clock and enable inputs for RTL
    uint32_t clock_div = 1;
    map<string, VulAsyncPort> async_ports;
    map<string, VulStaticQueue> async_queues;
    vector<VulAsyncRoute> async_routes;
    shared_ptr<const vulcomponent::Selection> component;
    shared_ptr<const vulcomponent::Definition> definition;
    vector<string> simulation_headers;
    std::map<string, vector<ConfigRealValue>> child_service_shapes;
    std::map<string, VulStaticReqServ> child_service_signatures;
    bool child_service_ports_materialized = false;

    // Ownership runs from the project root to its children, including while
    // elaboration is incomplete. A retained instance must not keep its tree alive.
    std::weak_ptr<VulStaticModuleInstance> parent;
    vector<shared_ptr<VulStaticModuleInstance>> children;

    VulInstanceID instance_id{}; // global unique instance id, assigned during module tree construction

    vector<InstanceName> instance_path; // full instance path from top
    string filepath; // relative filepath to top module dir
    ModuleName module_name;

    // Assigned before code generation. A definition can serve many physical nodes.
    size_t definition_variant = 0;
    size_t preorder_index = 0;

    // The concrete tree retains declaration names separately for generation identity.
    vector<VulReqServConnection> concrete_connections;
    unordered_set<ReqServName> child_driven_ports; // local ports driven by a child REQUEST
    VulStaticConfigLib connection_config;

    VulStaticConfigLib local_consts;
    VulStaticBundleLib local_bundles;

    // Generators enumerate ports by name. Logic and child declarations below
    // are lookup-only during emission. Their actual order comes from the plans.
    std::map<ReqServName, VulStaticReqServ>      requests;
    std::map<ReqServName, VulStaticReqServ>      services;
    std::map<ReqServName, VulStaticQuery>        queries;

    vector<VulStaticRegister> registers;
    vector<VulStaticPipeline> pipelines;
    vector<VulStagedPipeline> staged_pipelines;
    vector<VulStaticWire> wires;
    vector<VulStaticBRAM> brams;
    vector<VulStaticDigitalROM> roms;
    vector<VulStaticPriorityQueue> priority_queues;
    vector<VulStaticIDPool> id_pools;
    vector<VulStaticLinkedList> linked_lists;
    vector<VulStaticMap> maps;
    vector<VulStaticQueue> queues;

    unordered_map<ReqServName, VulLogicBlock> serv_logic_blocks;
    unordered_map<ReqServName, VulLogicBlock> query_logic_blocks;
    vector<VulTickBlock> tick_blocks;
    vector<string> helper_codes;
    VulDebugLocs helper_codes_debug;
    unordered_map<string, VulDebugLoc> declaration_locs;

    unordered_map<InstanceName, VulStaticInstanceDecl> instances;

    vector<VulReqServConnection>  req_connections;
    vector<VulStaticChildServiceUse> child_service_uses;
    vector<VulStaticChildQueryUse> child_query_uses;

    vector<VulInstanceID> update_seq; // local tick and children inheriting this clock only
    vector<VulScheduledAction> action_order; // flat plan, on the domain root only
    // Service slot (or tick index for the empty name) -> RTL evaluation order.
    std::map<ServiceEndpoint, size_t> logic_order;

    InstanceName instance_decl_name; // empty for top / synthetic instances
    vector<ConfigRealValue> instance_array_indices; // empty for scalar instance or top

    // Static snapshots retain the lowered ticks, without the original STAGE declarations.
    bool hasStagedPipeline() const {
        if (!staged_pipelines.empty()) return true;
        for (const auto &tick : tick_blocks)
            if (!tick.staged_pipeline.empty()) return true;
        return false;
    }
    bool clockBoundary() const;
    int requestPipelineLastStage(const VulStaticPipeline &pipe) const;
    int maxRequestPipelineLatency() const;
    VulDebugLoc declaration(const string &name) const;
    shared_ptr<VulStaticModuleInstance> requireParent() const;

    template<class F>
    void visitToRoot(F visit) const {
        visit(*this);
        for (auto p = parent.lock(); p; p = p->parent.lock()) visit(*p);
    }

    vector<string> normalizedInstancePath() const;
    string concatInstancePath(const string &sep, bool include_topsim = false) const;
    bool inArray() const;
    string definitionSuffix() const;
    string simClassName() const;
    string simConcreteClassName() const;
    string simDeclPath() const;
    string simImplPath() const;
    string rtlConcreteClassName() const;
    string rtlSvPath() const;
    string rtlConcreteHlsPath() const;
    string rtlConcreteSvPath() const;
};
