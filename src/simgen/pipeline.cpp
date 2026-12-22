// Copyright (c) 2026 Meng Chengzhen, in Shandong University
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
#include "apiinline/utils.hpp"
#include "debugmap.hpp"
#include "port_shape.h"

namespace simgen::detail {

// Evaluate arguments before the outer request, even for send(poll()). Use
// the same ARG copies and RESP references with and without a suspension.
static apiinline::InlineCode checkpoints(ModuleGenContext &ctx, const VulStaticPipeline &pipe) {
    using namespace apiinline;
    auto &out = ctx.decl_private_field;
    vector<Replacement> replacements;
    for (auto offset : pipe.returns)
        replacements.push_back({offset, offset + 6, "goto __vul_pipeline_finish"});
    for (const auto &call : pipe.calls) {
        const auto &req = ctx.mod.requests.at(call.name);
        const bool bulk = req.is_arrayed && call.coordinates.empty();
        const string params = bulk ? portBulkArguments(req) : req.signatureArgOnly();
        const string helper = "__vul_pipeline_call_" + std::to_string(call.begin);
        string captures = "this";
        for (const auto &arg : req.args) captures += ", " + arg.name;
        for (const auto &ret : req.rets) captures += ", &" + ret.name;
        string target = call.name;
        if (!call.coordinates.empty()) target += "<" + call.coordinates + ">";
        const string invoke = "[" + captures + "]() { return __vul_pipeline_owner->" +
            target + "(" + req.signatureArgNameList() + "); }";
        out.push_back("auto " + helper + "(" + params + ") {\n");
        if (pipe.latency == 1) {
            out.push_back("return " + invoke + "();\n}\n");
            replacements.push_back({call.begin, call.args_begin, helper + "("});
            continue;
        }
        out.push_back("return vulpipeline::Checkpoint{" + std::to_string(pipe.requests.at(call.name)) +
            ", \"" + pipe.name + "." + call.name + "\", " + invoke + "};\n}\n");
        replacements.push_back({call.begin, call.args_begin, "(co_await " + helper + "("});
        replacements.push_back({call.end - 1, call.end, "))"});
    }
    return applyReplacementsWithDebug(pipe.codelines, pipe.codelines_debug, std::move(replacements));
}

void emitRequestPipeline(ModuleGenContext &ctx, const VulStaticPipeline &pipe) {
    auto &out = ctx.decl_private_field;
    const string prefix = "__vul_pipeline_" + pipe.name;
    string signature, args, iv, ov;
    vector<string> locals, writes;
    for (const auto &name : pipe.endpoints) {
        const auto &reg = *std::find_if(ctx.mod.registers.begin(), ctx.mod.registers.end(),
            [&](const auto &r) { return r.name == name; });
        if (pipelineInput(reg.role)) {
            if (!args.empty()) { args += ", "; signature += ", "; }
            args += "__vul_store_" + name + ".get()";
            signature += "const " + reg.signature.toString() + " " + name;
            if (reg.role == VulRegisterRole::InputValid) iv = name;
        } else {
            ctx.impl_reg_reset_field.push_back("__vul_store_" + name + "._reset();\n");
            if (reg.role == VulRegisterRole::OutputValid) { ov = name; continue; }
            locals.push_back(reg.signature.toString() + " " + name + "{};\n");
            writes.push_back("__vul_pipeline_owner->__vul_store_" + name + ".setnext(" + name + ");\n");
        }
    }
    // All request stages are in [1, latency]. At latency 1 even writeback
    // happens in this activation, with setnext still committed on the edge.
    const bool scheduled = pipe.latency > 1;
    out.push_back("struct " + prefix + "_scope {\n" + ctx.mod_class_name + " *__vul_pipeline_owner;\n");
    if (scheduled) out.push_back("vulpipeline::Scheduler::Owner __vul_tasks{};\n");
    if (!ov.empty()) out.push_back("bool __vul_pipeline_completed = false;\n");
    vulDebugAppendLines(out, ctx.decl_private_field_debug, ctx.mod.helper_codes, ctx.mod.helper_codes_debug);
    auto body = checkpoints(ctx, pipe);
    out.push_back((scheduled ? "vulpipeline::Task compute(" : "void compute(") + signature + ") {\n");
    out.insert(out.end(), locals.begin(), locals.end());
    out.push_back("{\n");
    vulDebugAppendLines(out, ctx.decl_private_field_debug, body.lines, body.debug);
    out.push_back("}\n__vul_pipeline_finish:\n");
    if (!writes.empty() || !ov.empty()) {
        if (scheduled)
            out.push_back("co_await vulpipeline::Checkpoint{" + std::to_string(pipe.latency) + ", \"writeback\", [](){}};\n");
        out.insert(out.end(), writes.begin(), writes.end());
        if (!ov.empty()) out.push_back("__vul_pipeline_completed = true;\n");
    }
    out.push_back(scheduled ? "co_return;\n" : "return;\n");
    out.push_back("}\n} " + prefix + "_instance{this};\n");
    out.push_back("void " + prefix + "_execute() {\nauto &scope = " + prefix + "_instance;\n");
    if (!ov.empty()) out.push_back("scope.__vul_pipeline_completed = false;\n");
    if (scheduled) out.push_back("auto &scheduler = __vul_pipeline_clock();\nscheduler.wake(scope.__vul_tasks);\n");
    if (!iv.empty()) out.push_back("if (__vul_store_" + iv + ".get()) ");
    const string compute = "scope.compute(" + args + ")";
    out.push_back(scheduled ? "scheduler.resume(scope.__vul_tasks, " + compute + ");\n" : compute + ";\n");
    if (!ov.empty()) out.push_back("__vul_store_" + ov + ".setnext(scope.__vul_pipeline_completed);\n");
    out.push_back("}\n");
}
} // namespace simgen::detail
