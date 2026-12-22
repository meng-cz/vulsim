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

#include "simgen.h"
#include <set>

namespace simgen::detail {

inline const string CodeTab = "    ";

inline const string TickFunctionName = "on_current_tick";
inline const string ApplyTickFunctionName = "apply_next_tick";

inline const string RegisterClassName = "VulRegister";
inline const string RegisterArrayClassName = "VulRegisterArray";
inline const string BlockRAMClassName = "VulBRAM";
inline const string BlockRAM1RWClassName = "VulBRAM1RW";
inline const string ROMClassName = "VulROM";
inline const string QueueClassName = "VulQueue";
inline const string QueueMPClassName = "VulQueueMP";


// An array is dense within one parameter variant, even for partial COORD bindings.
struct ChildGroup {
    string field;
    vector<const VulStaticModuleInstance *> nodes;
    bool indexed() const { return nodes.front()->inArray(); }
};
struct ChildSlot {
    size_t group, index;
};
struct ChildLayout {
    vector<ChildGroup> groups;
    std::unordered_map<string, ChildSlot> slots;
    explicit ChildLayout(const VulStaticModuleInstance &mod);
    const VulStaticModuleInstance &node(const string &name) const;
};

struct PortTrace {
    vector<string> inputs, responses, returns;
    void begin(vector<string> &out, const VulStaticReqServ &port) const;
    void end(vector<string> &out, const VulStaticReqServ &port) const;
};

struct ModuleGenContext {
    std::map<string, PortTrace> port_traces;
    vector<string> register_samples;
    const PortTrace &portTrace(const string &name) const {
        static const PortTrace empty;
        auto it = port_traces.find(name);
        return it == port_traces.end() ? empty : it->second;
    }

    const VulStaticModuleInstance &mod;
    const ModuleDefinition &definition;
    const VulTraceTable &trace_table;
    const string mod_class_name;
    const ChildLayout children;
    std::set<string> parent_types;
    vector<string> decl_include_field;
    vector<string> decl_public_field;
    vector<string> decl_private_field;
    VulDebugLocs decl_private_field_debug;

    vector<string> impl_field;
    VulDebugLocs impl_field_debug;
    vector<string> impl_init_field;
    vector<string> impl_commit_field;
    VulDebugLocs impl_commit_field_debug;
    vector<string> impl_sys_reset_field;
    vector<string> impl_reg_reset_value_field;
    VulDebugLocs impl_reg_reset_value_field_debug;
    vector<string> impl_reg_reset_field;
    VulDebugLocs impl_reg_reset_field_debug;

    vector<string> bram_resources_files;

    ModuleGenContext(const ModuleDefinition &group, const VulTraceTable &table)
        : mod(*group.instances.front()), definition(group), trace_table(table),
          mod_class_name(mod.simConcreteClassName()), children(mod) {
        for (const auto &node : group.instances)
            parent_types.insert(node->requireParent()->simConcreteClassName());
    }
};

vector<string> genHeaderPrelude();
string indexExpression(vector<string> &out, const vector<size_t> &values,
                       const string &index, const string &table);
void emitChildStorage(ModuleGenContext &ctx);
void emitAsync(ModuleGenContext &ctx);
void emitClockSchedule(const VulStaticModuleInstance &top, vector<string> &out,
                       const vector<string> &clear_guards, bool scheduled, bool tracing);
string wrapperName(const VulStaticModuleInstance &node, const string &port);
void emitForwardService(ModuleGenContext &ctx, const VulStaticReqServ &port);
void emitSchedule(ModuleGenContext &ctx, vector<string> &out);
string _genStaticMemberTypeStr(const VulStaticBundleMember &member);
vector<string> _genStaticBundle(const VulStaticBundle &bundle);
void emitLocalDeclarations(ModuleGenContext &ctx);
struct ServiceCallGuard {
    ServiceCallGuard(const string &module, const VulStaticReqServ &port);
    void emitDeclaration(vector<string> &out) const;
    void emitClear(vector<string> &out) const;
    void emitCheck(vector<string> &out) const;
private:
    string declaration, clear, flag, message;
};

void emitTransactions(ModuleGenContext &ctx);
void emitResources(ModuleGenContext &ctx);
void emitHierarchy(ModuleGenContext &ctx);
void emitTicksAndHelpers(ModuleGenContext &ctx);
void emitRequestPipeline(ModuleGenContext &ctx, const VulStaticPipeline &pipe);
void emitTracing(ModuleGenContext &ctx);

} // namespace simgen::detail
