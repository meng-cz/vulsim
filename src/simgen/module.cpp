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
#include "module/stage_sites.hpp"
#include "elaboration/definition.hpp"
#include "debugmap.hpp"
#include <algorithm>

namespace simgen {
using namespace detail;

namespace detail {

void emitLocalDeclarations(ModuleGenContext &ctx) {
    const auto &mod = ctx.mod;
    auto &decl_private_field = ctx.decl_private_field;
    // local params and consts
    for (const auto &param : mod.bindings.parameters) {
        decl_private_field.push_back("static constexpr int64_t " + param.first + " = " + std::to_string(param.second) + ";\n");
    }
    for (const auto &constvar : mod.local_consts) {
        decl_private_field.push_back("static constexpr int64_t " + constvar.first + " = " + std::to_string(constvar.second) + ";\n");
    }
    // local bundles
    for (const auto &bundle_entry : mod.local_bundles) {
        auto bundle_lines = _genStaticBundle(bundle_entry);
        decl_private_field.insert(decl_private_field.end(), bundle_lines.begin(), bundle_lines.end());
        decl_private_field.push_back("\n");
    }

}

void emitTicksAndHelpers(ModuleGenContext &ctx) {
    const auto &mod = ctx.mod;
    const auto &mod_class_name = ctx.mod_class_name;
    auto &decl_private_field = ctx.decl_private_field;
    auto &decl_private_field_debug = ctx.decl_private_field_debug;
    auto &impl_field = ctx.impl_field;
    auto &impl_field_debug = ctx.impl_field_debug;
    // sim_execute is never run while the module is resetting.
    if (!mod.staged_pipelines.empty())
        decl_private_field.push_back("static constexpr bool __vul_sp_rstn = true;\n");
    // tick functions
    for (uint64_t i = 0; i < mod.tick_blocks.size(); i++) {
        const auto &tick = mod.tick_blocks[i];
        string tick_func_name = "__tick" + std::to_string(i);

        decl_private_field.push_back("void " + tick_func_name + "();\n");

        impl_field.push_back("void " + mod_class_name + "::" + tick_func_name + "() {\n");
        if (auto samples = ctx.stage_samples.find(i); samples != ctx.stage_samples.end()) {
            vector<string> annotated;
            vulmodule::stageStopSites(tick, &annotated);
            impl_field.push_back("[[maybe_unused]] uint32_t __vul_sp_stall_site = 0;\n");
            vulDebugAppendLines(impl_field, impl_field_debug, annotated, tick.codelines_debug);
            vulDebugAppendLines(impl_field, impl_field_debug, samples->second);
        } else vulDebugAppendLines(impl_field, impl_field_debug, tick.codelines, tick.codelines_debug);
        impl_field.push_back("}\n");
        impl_field.push_back("\n");
    }

    for (const auto &pipe : mod.pipelines) {
        if (!pipe.requests.empty()) {
            emitRequestPipeline(ctx, pipe);
            continue;
        }
        const string prefix = "__vul_pipeline_" + pipe.name;
        decl_private_field.push_back("struct " + prefix + "_scope {\n");
        vulDebugAppendLines(decl_private_field, decl_private_field_debug, mod.helper_codes, mod.helper_codes_debug);
        string signature = "void compute(";
        string arguments;
        string iv, ov;
        vector<const VulStaticRegister*> outputs;
        for (const auto &name : pipe.endpoints) {
            const auto it = std::find_if(mod.registers.begin(), mod.registers.end(), [&](const auto &r) { return r.name == name; });
            const auto &reg = *it;
            string type = reg.signature.toString();
            if (!reg.dims.empty()) type = "std::array<" + type + ", " + std::to_string(reg.dims[0]) + ">";
            if (reg.role == VulRegisterRole::OutputValid) { ov = name; outputs.push_back(&reg); continue; }
            if (!arguments.empty()) { arguments += ", "; signature += ", "; }
            signature += (pipelineInput(reg.role) ? "const " : "") + type + " &" + name;
            if (pipelineInput(reg.role)) {
                if (reg.dims.empty()) arguments += "__vul_store_" + name + ".get()";
                else {
                    string expression = type + "{";
                    for (int i = 0; i < reg.dims[0]; ++i) { if (i) expression += ", "; expression += "__vul_store_" + name + "[" + std::to_string(i) + "]"; }
                    arguments += expression + "}";
                }
                if (reg.role == VulRegisterRole::InputValid) iv = name;
            } else { arguments += prefix + "_result_" + name; outputs.push_back(&reg); }
        }
        decl_private_field.push_back(signature + ") {\n");
        vulDebugAppendLines(decl_private_field, decl_private_field_debug, pipe.codelines, pipe.codelines_debug);
        decl_private_field.push_back("}\n};\n");
        for (const auto *reg : outputs) {
            const string name = reg->name;
            string type = reg->signature.toString();
            if (!reg->dims.empty()) type = "std::array<" + type + ", " + std::to_string(reg->dims[0]) + ">";
            const string value = prefix + "_result_" + name;
            decl_private_field.push_back(type + " " + value + "{};\n");
            if (pipe.latency > 1) decl_private_field.push_back("std::array<" + type + ", " + std::to_string(pipe.latency - 1) + "> " + prefix + "_buffer_" + name + "{};\n");
        }
        // At execute the cursor names the oldest stage. Commit replaces only
        // that slot and advances all outputs (including valid) together.
        const string cursor = prefix + "_cursor";
        const string slot = pipe.latency > 2 ? cursor : "0";
        if (pipe.latency > 2)
            decl_private_field.push_back("size_t " + cursor + " = 0;\n");
        decl_private_field.push_back("void " + prefix + "_execute() {\n");
        const string result_valid = ov.empty() ? "" : prefix + "_result_" + ov;
        const string valid_buffer = ov.empty() ? "" : prefix + "_buffer_" + ov;
        if (!ov.empty()) {
            decl_private_field.push_back(result_valid + " = __vul_store_" + iv + ".get();\n");
            decl_private_field.push_back("if (" + result_valid + ") {\n");
        }
        decl_private_field.push_back(prefix + "_scope{}.compute(" + arguments + ");\n");
        if (!ov.empty()) decl_private_field.push_back("}\n");
        const string output_valid = pipe.latency == 1 ? result_valid : valid_buffer + "[" + slot + "]";
        for (const auto *reg : outputs) {
            const string name = reg->name;
            const bool guarded = !ov.empty() && name != ov;
            const string value = pipe.latency == 1 ? prefix + "_result_" + name : prefix + "_buffer_" + name + "[" + slot + "]";
            if (guarded) decl_private_field.push_back("if (" + output_valid + ") {\n");
            if (reg->dims.empty()) decl_private_field.push_back("__vul_store_" + name + ".setnext(" + value + ");\n");
            else for (int i = 0; i < reg->dims[0]; ++i) decl_private_field.push_back("__vul_store_" + name + ".setnext(" + std::to_string(i) + ", " + value + "[" + std::to_string(i) + "]);\n");
            if (guarded) decl_private_field.push_back("}\n");
            if (pipe.latency > 1) {
                const string insert_guard = guarded ? "if (" + result_valid + ") " : "";
                ctx.impl_commit_field.push_back(insert_guard + prefix + "_buffer_" + name +
                    "[" + slot + "] = " + prefix + "_result_" + name + ";\n");
            }
        }
        if (pipe.latency > 2)
            ctx.impl_commit_field.push_back("if (++" + cursor + " == " +
                std::to_string(pipe.latency - 1) + ") " + cursor + " = 0;\n");
        decl_private_field.push_back("}\n");
        decl_private_field.push_back("void " + prefix + "_reset() {\n");
        if (pipe.latency > 2) decl_private_field.push_back(cursor + " = 0;\n");
        for (const auto *reg : outputs) decl_private_field.push_back(prefix + "_result_" + reg->name + " = {};\n");
        decl_private_field.push_back(prefix + "_scope{}.compute(" + arguments + ");\n");
        if (!ov.empty()) decl_private_field.push_back(prefix + "_result_" + ov + " = __vul_store_" + iv + ".get();\n");
        for (const auto *reg : outputs) {
            const string value = prefix + "_result_" + reg->name;
            const string storage = "__vul_store_" + reg->name;
            decl_private_field.push_back(storage + "._set_reset_value(" + value + ");\n" + storage + "._reset();\n");
            if (pipe.latency > 1) decl_private_field.push_back("for (auto &stage : " + prefix + "_buffer_" + reg->name + ") stage = " + value + ";\n");
        }
        decl_private_field.push_back("}\n");
        ctx.impl_reg_reset_field.push_back(prefix + "_reset();\n");
    }

    if (mod.definition && mod.definition->body == vulcomponent::BodyKind::CppModel) {
        ctx.impl_commit_field.push_back("__vul_model_commit();\n");
        ctx.impl_reg_reset_field.push_back("__vul_model_reset();\n");
    }
    // helper field
    vulDebugAppendLines(decl_private_field, decl_private_field_debug, mod.helper_codes, mod.helper_codes_debug);

}

} // namespace detail

StaticModuleCodeHpp genStaticModuleCodeHpp(const ModuleDefinition &definition, const VulTraceTable &trace_table) {
    ModuleGenContext ctx(definition, trace_table);
    emitLocalDeclarations(ctx);
    emitTracing(ctx);
    emitTransactions(ctx);
    emitResources(ctx);
    emitHierarchy(ctx);
    emitAsync(ctx);
    emitTicksAndHelpers(ctx);

    const auto &mod = ctx.mod;
    const auto &mod_class_name = ctx.mod_class_name;
    auto &decl_include_field = ctx.decl_include_field;
    auto &decl_public_field = ctx.decl_public_field;
    auto &decl_private_field = ctx.decl_private_field;
    auto &decl_private_field_debug = ctx.decl_private_field_debug;
    auto &impl_field = ctx.impl_field;
    auto &impl_field_debug = ctx.impl_field_debug;
    auto &impl_init_field = ctx.impl_init_field;
    auto &impl_commit_field = ctx.impl_commit_field;
    auto &impl_commit_field_debug = ctx.impl_commit_field_debug;
    auto &impl_sys_reset_field = ctx.impl_sys_reset_field;
    auto &impl_reg_reset_value_field = ctx.impl_reg_reset_value_field;
    auto &impl_reg_reset_value_field_debug = ctx.impl_reg_reset_value_field_debug;
    auto &impl_reg_reset_field = ctx.impl_reg_reset_field;
    auto &impl_reg_reset_field_debug = ctx.impl_reg_reset_field_debug;
    auto &bram_resources_files = ctx.bram_resources_files;
    // preparation done, start generating code lines

    vector<string> decl = genHeaderPrelude();
    VulDebugLocs decl_debug;
    decl.push_back("#include \"common.h\"\n");
    decl.push_back("#include \"header.hpp\"\n");
    decl.push_back("#include \"vullib.h\"\n");
    const bool array = mod.inArray();
    const bool mixed = ctx.parent_types.size() > 1;
    if (mixed) decl.push_back("#include <variant>\n");
    const auto latency = mod.maxRequestPipelineLatency();
    const bool scheduled = latency > 1;
    const bool local_clock = scheduled && mod.clockBoundary();
    if (local_clock) {
        decl_private_field.push_back("vulpipeline::Scheduler __vul_tasks{" +
            std::to_string(latency) + "};\n");
        impl_sys_reset_field.push_back("__vul_tasks.reset();\n");
    }
    if (scheduled) decl.push_back("#include \"runtime/pipeline.hpp\"\n");
    decl.push_back("#include <stdexcept>\n");
    decl.push_back("\n");

    for (const auto &header : mod.simulation_headers)
        decl.push_back("#include \"" + header + "\"\n");

    // include child module decls
    for (const auto &line : decl_include_field) {
        decl.push_back(line);
    }
    decl.push_back("\n");

    string parent_type;
    for (const auto &type : ctx.parent_types) {
        decl.push_back("class " + type + ";\n");
        if (!parent_type.empty()) parent_type += ", ";
        parent_type += type + " *";
    }
    if (mixed) parent_type = "std::variant<" + parent_type + ">";
    decl.push_back("class " + mod_class_name + " {\n");
    auto harness = mod.requireParent();
    while (auto p = harness->parent.lock()) harness = std::move(p);
    decl.push_back("friend class " + harness->simClassName() + ";\n");
    decl.push_back("private:\n");
    decl.push_back(CodeTab + parent_type + " __parent;\n");
    if (array) {
        decl.push_back(CodeTab + "uint32_t __vul_slot;\n");
        decl.push_back(CodeTab + "uint32_t __vul_instance;\n");
    }

    // entry declarations
    decl.push_back("public:\n");
    if (scheduled) decl.push_back("vulpipeline::Scheduler &__vul_pipeline_clock();\n");
    decl.push_back("void " + TickFunctionName + "();\n");
    decl.push_back("void " + ApplyTickFunctionName + "();\n");
    if (!trace_table.empty()) decl.push_back("void __vul_trace_registers(bool recursive);\n");
    decl.push_back("void __sys_reset();\n");
    decl.push_back("void __init_reg_reset_values();\n");
    decl.push_back("void __reg_reset();\n");
    decl.push_back("void reset() { __sys_reset(); __reg_reset(); }\n");
    decl.push_back("void init();\n");
    decl.push_back("\n");

    // Array elements live in place. Bind them only after their parent exists.
    if (array) {
        decl.push_back("void __vul_bind(" + parent_type + " parent, size_t slot, size_t instance) {\n");
        decl.push_back(CodeTab + "__parent = parent;\n");
        decl.push_back(CodeTab + "__vul_slot = slot;\n");
        decl.push_back(CodeTab + "__vul_instance = instance;\n");
    } else {
        decl.push_back(mod_class_name + "(" + parent_type + " parent) : __parent(parent) {\n");
    }
    decl.push_back(CodeTab + "init();\n");
    decl.push_back(CodeTab + "__init_reg_reset_values();\n");
    decl.push_back(CodeTab + "__reg_reset();\n");
    decl.push_back("}\n");
    decl.push_back("\n");

    // private member declaration
    decl.push_back("private:\n");
    vulDebugAppendLines(decl, decl_debug, decl_private_field, decl_private_field_debug);
    decl.push_back("\n");

    // public member declaration
    decl.push_back("public:\n");
    for (const auto &line : decl_public_field) {
        decl.push_back(line);
    }
    decl.push_back("\n");

    decl.push_back("};\n");
    decl.push_back("\n");



    vector<string> impl = genHeaderPrelude();
    VulDebugLocs impl_debug;

    impl.push_back("#include \"" + mod.simDeclPath() + "\"\n");
    if (scheduled) {
        const string clock = local_clock ? "__vul_tasks" : mixed
            ? "std::visit([](auto *p) -> auto& { return p->__vul_pipeline_clock(); }, __parent)"
            : "__parent->__vul_pipeline_clock()";
        impl.push_back("vulpipeline::Scheduler &" + mod_class_name +
            "::__vul_pipeline_clock() { return " + clock + "; }\n");
    }
    impl.push_back("\n");

    impl.push_back("void " + mod_class_name + "::" + TickFunctionName + "() {\n");
    emitSchedule(ctx, impl);
    impl.push_back("}\n\n");

    // apply tick function implementations
    impl.push_back("void " + mod_class_name + "::" + ApplyTickFunctionName + "() {\n");
    if (local_clock) impl.push_back("__vul_tasks.advance();\n");
    vulDebugAppendLines(impl, impl_debug, impl_commit_field, impl_commit_field_debug);
    if (!ctx.register_samples.empty()) impl.push_back("__vul_trace_registers(false);\n");
    impl.push_back("}\n");

    // Reset is visible even when a divided or independent clock is idle.
    if (!trace_table.empty()) {
        impl.push_back("void " + mod_class_name + "::__vul_trace_registers(bool recursive) {\n");
        impl.insert(impl.end(), ctx.register_samples.begin(), ctx.register_samples.end());
        for (const auto &group : ctx.children.groups) {
            const auto access = group.indexed() ? "for (auto &cell : " + group.field + ") cell." : group.field + "->";
            impl.push_back("if (recursive) " + access + "__vul_trace_registers(true);\n");
        }
        impl.push_back("}\n");
    }

    // sys reset function implementations
    impl.push_back("void " + mod_class_name + "::__sys_reset() {\n");
    impl.insert(impl.end(), impl_sys_reset_field.begin(), impl_sys_reset_field.end());
    impl.push_back("}\n");
    impl.push_back("\n");

    // register reset value initialization function implementations
    impl.push_back("void " + mod_class_name + "::__init_reg_reset_values() {\n");
    vulDebugAppendLines(impl, impl_debug, impl_reg_reset_value_field, impl_reg_reset_value_field_debug);
    impl.push_back("}\n");
    impl.push_back("\n");

    // reg reset function implementations
    impl.push_back("void " + mod_class_name + "::__reg_reset() {\n");
    vulDebugAppendLines(impl, impl_debug, impl_reg_reset_field, impl_reg_reset_field_debug);
    impl.push_back("}\n");
    impl.push_back("\n");

    // init function implementations
    impl.push_back("void " + mod_class_name + "::init() {\n");
    impl.insert(impl.end(), impl_init_field.begin(), impl_init_field.end());
    impl.push_back("}\n");
    impl.push_back("\n");

    // other function implementations
    vulDebugAppendLines(impl, impl_debug, impl_field, impl_field_debug);

    vulDebugSplitLines(decl, decl_debug);
    vulDebugSplitLines(impl, impl_debug);
    return {decl, decl_debug, vulDebugBuildGeneratedMap(decl_debug), impl, impl_debug, vulDebugBuildGeneratedMap(impl_debug), bram_resources_files};
}

} // namespace simgen
