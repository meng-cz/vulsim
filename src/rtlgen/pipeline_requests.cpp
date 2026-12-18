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
#include "common.hpp"

namespace rtlgen::detail {

// An invocation occupies one stage per cycle. Only occupancy needs reset:
// a flushed or invalid invocation cannot drive a request or update data.
void emitPipelineRequests(RTLGenContext &ctx, const VulStaticPipeline &pipe,
                          PipelineRTLUnit &unit, vector<string> &body, bool check_order) {
    const string active = "__vul_pipeline_active_" + pipe.name;
    EmissionScope origin(ctx, pipe.declaration_loc);
    const string last = std::to_string(pipe.latency - 1);
    string valid = "1'b1";
    for (const auto &name : pipe.endpoints) {
        const auto &regs = ctx.module.registers;
        const auto reg = std::find_if(regs.begin(), regs.end(), [&](const auto &r) { return r.name == name; });
        if (reg->role == VulRegisterRole::InputValid) valid = "__vul_pipeline_q_" + name;
        if (reg->role == VulRegisterRole::OutputValid)
            ctx.rtl_logic.push_back("assign __vul_pipeline_d_" + name + " = " + active + "[" + last + "];\n");
    }
    ctx.rtl_decl.push_back("wire [" + last + ":0] " + active + ";\n");
    ctx.rtl_logic.push_back("assign " + active + "[0] = rstn && " + valid + ";\n");
    if (pipe.latency > 1) {
        const string delayed = active + "_q";
        ctx.rtl_decl.push_back("reg [" + last + ":1] " + delayed + ";\n");
        ctx.rtl_logic.push_back("always @(posedge clk) begin\n  if (!rstn) " + delayed +
            " <= '0;\n  else " + delayed + " <= " + active + "[" + std::to_string(pipe.latency-2) + ":0];\nend\n");
        ctx.rtl_logic.push_back("assign " + active + "[" + last + ":1] = " + delayed + ";\n");
    }

    // A single per-activation stage variable is threaded through the
    // request helpers. Only the sticky error bit is sampled at retirement.
    if (check_order) {
        const string error = "__vul_pipeline_order_error";
        const string wire = error + "_" + pipe.name;
        unit.source.push_back("#pragma output_port " + error + "\nbool " + error + ";\n");
        unit.bindings.emplace_back(error, wire);
        body.push_back(error + " = false;\n");
        ctx.rtl_decl.push_back("wire " + wire + ";\n");
        ctx.rtl_logic.push_back("always @(posedge clk) if (rstn && " + active + "[" + last +
            "] && " + wire + ") $fatal(1, \"PIPELINE stage order violation in " + pipe.name + "\");\n");
    }

    for (const auto &[name, stage] : pipe.requests) {
        EmissionScope request(ctx, ctx.declaration(name));
        const auto &req = ctx.module.requests.at(name);
        const string count = std::to_string(req.array_size);
        const string raw = "__vul_pipeline_call_" + name;
        const string vld = reqservVldPort(name);
        ctx.rtl_decl.push_back("wire " + raw + (req.is_arrayed ? "[" + count + "]" : "") + ";\n");
        auto port = [&](const string &signal, string type, bool input) {
            if (req.is_arrayed) type = "std::array<" + type + ", " + count + ">";
            unit.source.push_back(string("#pragma ") + (input ? "input_port " : "output_port ") + signal + "\n");
            unit.source.push_back(type + " " + signal + ";\n");
            unit.debug.resize(unit.source.size() - 2, pipe.declaration_loc);
            unit.debug.resize(unit.source.size(), ctx.declaration(name));
            unit.bindings.emplace_back(signal, signal == vld ? raw : signal);
            unit.port_stages.emplace(signal, stage - 1);
            if (!input) {
                for (uint32_t i = 0; i < req.array_size; ++i)
                    body.push_back(signal + (req.is_arrayed ? "[" + std::to_string(i) + "]" : "") + " = 0;\n");
            }
        };
        port(vld, "bool", false);
        if (req.has_handshake) port(reqservRdyPort(name), "bool", true);
        auto data = [&](const VulStaticArg &arg, bool input) {
            auto info = procArg(arg, ctx.local_bundlelib);
            port(reqservArgPort(name, arg.name), "Int<" + std::to_string(info.width) + ">", input);
        };
        for (const auto &arg : req.args) data(arg, false);
        for (const auto &ret : req.rets) data(ret, true);
        for (uint32_t i = 0; i < req.array_size; ++i) {
            const string index = req.is_arrayed ? "[" + std::to_string(i) + "]" : "";
            ctx.rtl_logic.push_back("assign " + vld + index + " = rstn && " + active + "[" +
                std::to_string(stage - 1) + "] && " + raw + index + ";\n");
        }
    }
}
} // namespace rtlgen::detail
