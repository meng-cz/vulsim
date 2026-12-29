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

#include "emission/names.hpp"
#include "detail.hpp"
#include "common.hpp"
#include "emission/headers.hpp"
#include "debugmap.hpp"
#include <filesystem>
#include <limits>

namespace rtlgen {
namespace detail {
void _procConstAndBundle(RTLGenContext &ctx, vector<string> &config_header) {
    VulErrorContextGuard guard("processing local configlib and bundlelib");

    // RTLzz treats file-scope variables in the primary source as ports.
    // A per-module header keeps real int64_t constants in scope for helpers,
    // pipeline computations and resets without rewriting member identifiers.
    if (!ctx.local_configlib.empty()) {
        const auto path = std::filesystem::path(emission::rtlConcreteHlsPath(ctx.module)).filename().string();
        vulDebugAppendLine(ctx.hls_header, ctx.hls_header_debug, "#include \"" + path + ".config.hpp\"\n");
        config_header = {"#pragma once\n", "#include <cstdint>\n"};
        for (const auto &[name, value] : ctx.local_configlib) {
            const string literal = value == std::numeric_limits<int64_t>::min()
                ? "(-9223372036854775807LL - 1)" : std::to_string(value);
            config_header.push_back("constexpr int64_t " + name + " = " + literal + ";\n");
        }
    }

    for (const auto &bundle : ctx.local_bundlelib) {
        EmissionScope origin(ctx, ctx.declaration(bundle.name));
        auto bundle_lines = simgen::genStaticBundle(bundle);
        ctx.hls_header.insert(ctx.hls_header.end(), bundle_lines.begin(), bundle_lines.end());
        ctx.hls_header.push_back("\n");
    }

    vulDebugNormalize(ctx.hls_header, ctx.hls_header_debug);
    ctx.hls_header_debug.insert(ctx.hls_header_debug.end(), ctx.global_helper_debug.begin(), ctx.global_helper_debug.end());
    for (const auto &line : ctx.global_helper_codes) {
        if (line.ends_with("\n")) {
            ctx.hls_header.push_back(line);
        } else {
            ctx.hls_header.push_back(line + "\n");
        }
    }
    if (!ctx.global_helper_codes.empty()) {
        ctx.hls_header.push_back("\n");
    }

    vulDebugAppendLines(ctx.hls_header, ctx.hls_header_debug, ctx.module.helper_codes, ctx.module.helper_codes_debug);
    if (!ctx.module.helper_codes.empty()) {
        ctx.hls_header.push_back("\n");
        ctx.hls_header_debug.push_back({});
    }
};

void _procWires(RTLGenContext &ctx) {
    VulErrorContextGuard guard("processing wires");

    for (const auto &wire : ctx.module.wires) {
        EmissionScope origin(ctx, ctx.declaration(wire.name));
        string def = wire.signature.toString() + " " + wire.name + ";\n";
        ctx.hls_init.push_back(def);
        ctx.hls_init_debug.push_back({});
        ctx.hls_init.push_back("{\n");
        ctx.hls_init_debug.push_back({});
        vulDebugAppendLines(ctx.hls_init, ctx.hls_init_debug, wire.reset_codelines, wire.reset_codelines_debug);
        ctx.hls_init.push_back("}\n");
        ctx.hls_init_debug.push_back({});
    }
};


} // namespace detail

} // namespace rtlgen
