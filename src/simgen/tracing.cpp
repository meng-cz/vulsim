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

namespace simgen {
namespace detail {

void emitTracing(ModuleGenContext &ctx) {
    const auto &mod = ctx.mod;
    auto &decl_private_field = ctx.decl_private_field;
    auto &impl_init_field = ctx.impl_init_field;
    auto &impl_commit_field = ctx.impl_commit_field;
    // A matcher may select just one coordinate, including below a shared parent.
    struct Selection {
        const VulTracedSignal *signal;
        vector<const VulStaticModuleInstance *> nodes;
    };
    std::map<SignalPath, Selection> selected;
    for (const auto &node : ctx.definition.instances) {
        for (const auto &signal : ctx.trace_table.at(node->instance_id)) {
            auto &selection = selected[signal.signal_path];
            selection.signal = &signal;
            selection.nodes.push_back(node.get());
        }
    }
    size_t i = 0;
    const bool shared = ctx.definition.instances.size() > 1;
    for (const auto &[path, selection] : selected) {
        const auto &sig = *selection.signal;
        const string traceid_var = "_trace_id_" + std::to_string(i++);
        string regname = path.substr(0, path.find_first_of(".["));
        string access_path = path.substr(regname.size());
        bool is_reg_array = false;
        for (const auto &reg : mod.registers) {
            if (reg.name == regname) {
                is_reg_array = !reg.dims.empty();
                if (reg.role != VulRegisterRole::Ordinary) regname = "__vul_store_" + regname;
                break;
            }
        }
        if (!is_reg_array) {
            regname = regname + ".get()"; // .和[]运算符不能被隐式类型转换
        }
        access_path = regname + access_path;
        if (sig.bit_width > 64) {
            access_path = access_path + ".get_data()";
        } else if (sig.is_fixint) {
            access_path = "(" + access_path + ").template to<uint64_t>()";
        } else {
            access_path = "static_cast<uint64_t>(" + access_path + ")";
        }

        decl_private_field.push_back("uint32_t " + traceid_var + " = UINT32_MAX;\n");
        if (shared) impl_init_field.push_back("switch (__vul_instance) {\n");
        for (const auto *node : selection.nodes) {
            const string name = node->concatInstancePath(".") + "." + path;
            const string prefix = shared ? "case " + std::to_string(node->preorder_index) + ": " : "";
            impl_init_field.push_back(prefix + traceid_var + " = trace_registe_signal(\"" + name + "\", " +
                std::to_string(sig.bit_width) + ");" + (shared ? " break;" : "") + "\n");
        }
        if (shared) impl_init_field.push_back("}\n");
        const string guard = selection.nodes.size() == ctx.definition.instances.size()
            ? "" : "if (" + traceid_var + " != UINT32_MAX) ";
        impl_commit_field.push_back(guard + "trace_record(" + traceid_var + ", " + access_path + ");\n");
    }
}

} // namespace detail

} // namespace simgen
