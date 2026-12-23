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

// Capture inputs before running user code, including when an ARG aliases a
// RESP. Only wrap the body if a result must be sampled after an early return.
void PortTrace::begin(vector<string> &out, const VulStaticReqServ &port) const {
    out.insert(out.end(), inputs.begin(), inputs.end());
    if (!responses.empty() || !returns.empty())
        out.push_back(port.has_handshake ? "const bool __vul_trace_result = [&]() -> bool {\n" : "[&]() -> void {\n");
}

void PortTrace::end(vector<string> &out, const VulStaticReqServ &port) const {
    if (responses.empty() && returns.empty()) return;
    out.push_back("}();\n");
    out.insert(out.end(), returns.begin(), returns.end());
    // RESP can carry a combinational value even when the handshake fails.
    out.insert(out.end(), responses.begin(), responses.end());
    if (port.has_handshake) out.push_back("return __vul_trace_result;\n");
}

static string sampleValue(const VulTracedSignal &sig, const string &expr) {
    if (sig.bit_width > 64) {
        if (sig.is_fixint) return expr + ".get_data()";
        // Native int128_t and uint128_t use the same low-word-first layout.
        return "std::array<uint64_t, 2>{static_cast<uint64_t>(" + expr +
               "), static_cast<uint64_t>(static_cast<uint128_t>(" + expr + ") >> 64)}";
    }
    if (sig.is_fixint) return "(" + expr + ").template to<uint64_t>()";
    string value = "static_cast<uint64_t>(" + expr + ")";
    if (sig.is_signed && sig.bit_width < 64)
        value += " & ((uint64_t{1} << " + std::to_string(sig.bit_width) + ") - 1)";
    return value;
}

void emitTracing(ModuleGenContext &ctx) {
    if (ctx.trace_table.empty()) return;
    const auto &mod = ctx.mod;
    struct Selection {
        const VulTracedSignal *signal;
        vector<const VulStaticModuleInstance *> nodes;
    };
    std::map<SignalPath, Selection> selected;
    for (const auto &node : ctx.definition.instances) {
        auto it = ctx.trace_table.find(node->instance_id);
        if (it == ctx.trace_table.end()) continue;
        for (const auto &signal : it->second) {
            auto &selection = selected[signal.signal_path];
            selection.signal = &signal;
            selection.nodes.push_back(node.get());
        }
    }
    size_t i = 0;
    const bool shared = ctx.definition.instances.size() > 1;
    auto &init = ctx.impl_init_field;
    for (const auto &[path, selection] : selected) {
        const auto &sig = *selection.signal;
        const bool transaction = sig.kind != TraceKind::Register;
        const string id = "__vul_trace_id_" + std::to_string(i++);
        ctx.decl_private_field.push_back("uint32_t " + id + " = UINT32_MAX;\n");
        if (shared) init.push_back("switch (__vul_instance) {\n");
        for (const auto *node : selection.nodes) {
            const string name = node->concatInstancePath(".") + "." + path;
            const string prefix = shared ? "case " + std::to_string(node->preorder_index) + ": " : "";
            init.push_back(prefix + id + " = trace_registe_signal(\"" + name + "\", " +
                std::to_string(sig.bit_width) + (transaction ? ", true" : "") + ");" + (shared ? " break;" : "") + "\n");
        }
        if (shared) init.push_back("}\n");
        string guard = selection.nodes.size() == ctx.definition.instances.size()
            ? "" : "if (this->" + id + " != UINT32_MAX) ";
        const string name = path.substr(0, path.find_first_of(".["));
        auto record = [&](const string &value) { return guard + "trace_record(this->" + id + ", " + value + ");\n"; };
        if (!transaction) {
            for (const auto &reg : mod.registers) {
                const auto &prefix = reg.trace_path.empty() ? reg.name : reg.trace_path;
                if (!path.starts_with(prefix) || (path.size() != prefix.size() &&
                    path[prefix.size()] != '.' && path[prefix.size()] != '[')) continue;
                const string storage = reg.role == VulRegisterRole::Ordinary ? reg.name : "__vul_store_" + reg.name;
                const string access = storage + (reg.dims.empty() ? ".get()" : "") + path.substr(prefix.size());
                ctx.register_samples.push_back(record(sampleValue(sig, access)));
                break;
            }
            continue;
        }

        if (sig.kind == TraceKind::Stage) {
            ctx.stage_samples[sig.slot].push_back(record("__vul_sp_" + path.substr(path.rfind('.') + 1)));
            continue;
        }
        const auto dot = path.find('.');
        const bool alias = mod.child_service_shapes.contains(name);
        if (path.find('[') < dot)
            guard += string(alias ? "if (__vul_index == " : "if constexpr (IDX == ") + std::to_string(sig.slot) + ") ";
        auto &trace = ctx.port_traces[name];
        if (sig.kind == TraceKind::Call) trace.inputs.push_back(record("true"));
        else if (sig.kind == TraceKind::Return) trace.returns.push_back(record("__vul_trace_result"));
        else {
            const auto value = sampleValue(sig, path.substr(dot + 1));
            if (sig.kind == TraceKind::Argument) trace.inputs.push_back(record(value));
            else trace.responses.push_back(record(value));
        }
    }
}

} // namespace detail
} // namespace simgen
