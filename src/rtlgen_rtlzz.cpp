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
#include "rtlgen.h"
#include "rtlgen/common.hpp"
#include "type.h"
#include "module/instance.hpp"

#include "debugmap.hpp"
#include "rtlzz_bridge.hpp"

#include <algorithm>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <set>
#include <tuple>
#include <cctype>
#include <unordered_set>

namespace rtlgen {

namespace {

// The line map is available in memory even when --release omits .dbgmap.
// Never use a generated column as a VUL column after API expansion.
string sourceDiagnostic(const RTLzzLogicRTLResult &failure, const VulDebugLocs &locations,
                        const VulStaticModuleInstance &module) {
    if (!failure.error_line || failure.error_line > locations.size()) return {};
    const auto &source = locations[failure.error_line - 1];
    if (!source.valid()) return {};
    const auto contains = [&](const VulDebugLocs &lines) {
        return std::any_of(lines.begin(), lines.end(), [&](const auto &loc) {
            return loc.line == source.line && loc.file == source.file;
        });
    };
    std::set<string> owners;
    for (const auto &tick : module.tick_blocks)
        if (contains(tick.codelines_debug))
            owners.insert(tick.staged_pipeline.empty() ? "tick" : tick.staged_pipeline + "." + tick.stage_name);
    for (const auto &[name, block] : module.serv_logic_blocks)
        if (contains(block.codelines_debug) || contains(block.cond_codelines_debug))
            owners.insert("service " + name);
    for (const auto &[name, block] : module.query_logic_blocks)
        if (contains(block.codelines_debug)) owners.insert("query " + name);
    string result = source.file + ":" + std::to_string(source.line);
    if (source.column) result += ":" + std::to_string(source.column);
    if (owners.size() == 1) result += " [" + *owners.begin() + "]";
    return result + ": ";
}

string generatedLocation(const string &path, const RTLzzLogicRTLResult &failure) {
    if (!failure.error_line) return path;
    string result = path + ":" + std::to_string(failure.error_line);
    if (failure.error_column) result += ":" + std::to_string(failure.error_column);
    return result;
}

string resetLiteral(int width, const vector<std::uint64_t>& words, int element) {
    const std::size_t stride = (static_cast<std::size_t>(width)+63)/64;
    if (width <= 0 || (element+1)*stride > words.size()) throw VulException("Invalid pipeline output reset shape");
    std::ostringstream hex;
    hex << std::hex << words[element*stride+stride-1];
    for (std::size_t limb = stride-1; limb>0; --limb) hex << std::setw(16) << std::setfill('0') << words[element*stride+limb-1];
    return std::to_string(width) + "'h" + hex.str();
}

void appendTextAsLines(vector<string> &lines, const string &text) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t next = text.find('\n', pos);
        if (next == string::npos) {
            lines.push_back(text.substr(pos) + "\n");
            return;
        }
        lines.push_back(text.substr(pos, next - pos + 1));
        pos = next + 1;
    }
}

void indexSignals(RTLGenResult &result, const vector<string> &lines, size_t offset,
                  const string &scope, const VulDebugLocs &source,
                  const RTLzzLogicRTLResult *compiled = nullptr,
                  const VulDebugLoc &pipeline = {}) {
    auto attach = [&](SignalTrace &trace, const vector<uint32_t> &refs) {
        std::set<std::tuple<string, uint32_t, uint32_t>> seen;
        for (const auto &loc : trace.locations) seen.emplace(loc.file, loc.line, loc.column);
        for (auto ref : refs) {
            if (!ref || ref > source.size()) continue;
            const auto &loc = source[ref - 1];
            if (loc.valid() && seen.emplace(loc.file, loc.line, loc.column).second)
                trace.locations.push_back(loc);
        }
    };
    std::unordered_set<string> unmapped;
    for (size_t i = 0; i < lines.size(); ++i) {
        // Keep both spellings searchable. A real port or wire takes
        // precedence over an alias with the same VUL spelling.
        if (!compiled && lines[i].starts_with("// VUL_SV_NAME ") && i + 1 < lines.size()) {
            std::istringstream mapping(lines[i].substr(sizeof("// VUL_SV_NAME ") - 1));
            string original, emitted;
            if (mapping >> original >> emitted) {
                SignalTrace trace;
                trace.rtl_line = offset + i + 2;
                if (source[i].valid()) trace.locations.push_back(source[i]);
                // Register declarations will be indexed on the next line.
                if (detail::declaredSignal(lines[i + 1]).empty())
                    result.signal_traces.emplace(emitted, trace);
                result.signal_traces.try_emplace(original, trace);
            }
            continue;
        }
        auto name = detail::declaredSignal(lines[i]);
        if (name.empty()) continue;
        auto &trace = result.signal_traces[scope + name];
        trace.rtl_line = offset + i + 1;
        if (!compiled) {
            if (source[i].valid()) trace.locations.insert(trace.locations.begin(), source[i]);
        } else {
            auto it = compiled->signal_lines.find(name);
            if (it != compiled->signal_lines.end()) attach(trace, it->second);
            if (trace.locations.empty()) unmapped.insert(name);
        }
    }
    // A folded constant array may have no MLIR location. In this case
    // identify direct reads only, using complete names in this scope. Never
    // propagate an inferred location through a second level of logic.
    if (!unmapped.empty()) {
        const SignalTrace *consumer = nullptr;
        for (const auto &line : lines) {
            std::string_view text(line);
            text = text.substr(0, text.find("//"));
            if (!consumer) {
                const auto eq = text.find('=');
                if (eq == string::npos) continue;
                auto name = detail::declaredSignal(line);
                if (name.empty()) {
                    std::istringstream lhs(line.substr(0, eq));
                    string keyword;
                    if (!(lhs >> keyword >> name) || keyword != "assign") continue;
                    name.resize(std::min(name.size(), name.find('[')));
                }
                auto it = result.signal_traces.find(scope + name);
                if (it == result.signal_traces.end() || unmapped.contains(name)) continue;
                consumer = &it->second;
                text.remove_prefix(eq + 1);
            }
            for (size_t i = 0; i < text.size();) {
                auto begin = i;
                while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) ||
                       text[i] == '_' || text[i] == '$')) ++i;
                if (begin == i) { ++i; continue; }
                string name(text.substr(begin, i - begin));
                if (!unmapped.contains(name)) continue;
                auto &trace = result.signal_traces.at(scope + name);
                trace.relation = "use";
                for (const auto &loc : consumer->locations) {
                    if (std::none_of(trace.locations.begin(), trace.locations.end(), [&](const auto &old) {
                        return old.file == loc.file && old.line == loc.line && old.column == loc.column;
                    })) trace.locations.push_back(loc);
                }
            }
            if (text.find(';') != string::npos) consumer = nullptr;
        }
        if (pipeline.valid()) {
            for (const auto &name : unmapped) {
                auto &trace = result.signal_traces.at(scope + name);
                if (!trace.locations.empty()) continue;
                trace.relation = "pipeline";
                trace.locations.push_back(pipeline);
            }
        }
    }
    if (compiled) {
        for (const auto &[name, refs] : compiled->binding_lines) {
            auto it = result.signal_traces.find(name);
            if (it != result.signal_traces.end()) attach(it->second, refs);
        }
    }
}

void finalizeDebug(RTLGenResult &result) {
    std::erase_if(result.signal_traces, [](const auto &entry) { return !entry.second.rtl_line; });
    for (const auto &[name, trace] : result.signal_traces) {
        if (!trace.locations.empty())
            result.rtl_skeleten_debug.at(trace.rtl_line - 1) = trace.locations.front();
    }
    result.rtl_skeleten_debug_lines = vulDebugBuildGeneratedMap(result.rtl_skeleten_debug);
}

} // namespace

LogicRTLResult appendLogicRTL(
    RTLGenResult &result,
    const VulStaticModuleInstance &module,
    const string &logic_hls_filepath,
    const string &lib_include_dir,
    int unroll_limit,
    bool release,
    bool use_circt,
    std::function<void(const std::string &)> progress_callback,
    const PipelineTimingConfig* timing
) {
    const RTLzzCompileConfig defaults{
        .lib_include_dir = lib_include_dir,
        .unroll_limit = unroll_limit,
        .release = release,
        .use_circt = use_circt,
        .progress_callback = std::move(progress_callback),
    };
    vector<string> pipeline_debug;
    if (!release)
        indexSignals(result, result.rtl_skeleten_codes, 0, "", result.rtl_skeleten_debug);
    std::map<string, vector<std::uint64_t>> output_reset_values;
    for (const auto &unit : result.pipelines) {
        const string path = logic_hls_filepath + ".pipeline_" + unit.name + ".cpp";
        struct Cleanup { string path; bool enabled; ~Cleanup() { if (enabled) { std::error_code ec; std::filesystem::remove(path, ec); } } } cleanup{path, release};
        { std::ofstream file(path); if (!file) throw VulException("Cannot write pipeline source: " + path); for (const auto &line : unit.source) file << line; }
        auto config = defaults;
        auto &pipeline = config.pipeline;
        pipeline.register_stages = unit.latency - 1;
        pipeline.decomp = unit.decomp;
        pipeline.timing = timing;
        pipeline.port_stages = unit.port_stages;
        pipeline.input_valid_name = unit.input_valid_name;
        pipeline.output_valid_name = unit.output_valid_name;
        if (unit.kind == PipelineKind::Compute) {
            const string reset_path = path + ".reset.cpp";
            Cleanup reset_cleanup{reset_path, release};
            { std::ofstream file(reset_path); if (!file) throw VulException("Cannot write reset source: " + reset_path); for (const auto &line : unit.reset_source) file << line; }
            auto probe = defaults;
            probe.use_circt = false;
            probe.pipeline.reset_enabled = true;
            probe.pipeline.reset_probe = true;
            auto reset_inputs = generateLogicRTLWithRTLzz(reset_path, unit.reset_top, {}, probe);
            if (!reset_inputs.ok) {
                LogicRTLResult error;
                error.ok = false;
                error.error = "Input reset values for pipeline '" + unit.name + "': " + reset_inputs.error;
                error.error += "\nPipeline source: " + unit.declaration_loc.file + ":" + std::to_string(unit.declaration_loc.line);
                if (reset_inputs.error_line) error.error += "\nGenerated source: " + generatedLocation(reset_path, reset_inputs);
                error.error_debug_codelines = std::move(reset_inputs.error_debug_codelines);
                if (error.error_debug_codelines.empty()) error.error_debug_codelines.push_back(error.error + "\n");
                return error;
            }
            pipeline.reset_enabled = true;
            pipeline.input_reset_values = std::move(reset_inputs.output_reset_values);
        }
        if (!release) vulDebugWriteMapToFile(vulDebugBuildGeneratedMap(unit.debug), path + ".dbgmap");
        const string step = "pipeline " + unit.name + ": latency=" + std::to_string(unit.latency) + (use_circt ? ", CIRCT" : ", native RTLZZ");
        if (defaults.progress_callback) defaults.progress_callback(step);
        else std::cerr << "[vulrtlgen] module " << emission::concreteClassName(module) << ": " << step << "\n";
        auto compiled = generateLogicRTLWithRTLzz(path, unit.top_function, unit.bindings, config);
        if (!compiled.ok) {
            LogicRTLResult error;
            error.ok = false;
            error.error = sourceDiagnostic(compiled, unit.debug, module) +
                          "Pipeline '" + unit.name + "' in " + emission::concreteClassName(module) + ": " + compiled.error;
            error.error += "\nPipeline source: " + unit.declaration_loc.file + ":" + std::to_string(unit.declaration_loc.line);
            if (compiled.error_line) error.error += "\nGenerated source: " + generatedLocation(path, compiled);
            error.error_debug_codelines = std::move(compiled.error_debug_codelines);
            if (error.error_debug_codelines.empty()) error.error_debug_codelines.push_back(error.error + "\n");
            error.error_signal_debug_text = std::move(compiled.error_signal_debug_text);
            error.error_signal_names = std::move(compiled.error_signal_names);
            return error;
        }
        for (const auto &[name, shape] : unit.output_shapes) {
            auto values = compiled.output_reset_values.find("__vul_port_" + name);
            const auto [width, count] = shape;
            if (values == compiled.output_reset_values.end() || values->second.size() != ((width+63)/64)*count) throw VulException("Missing output reset value: " + name);
            output_reset_values[name] = values->second;
            string report = "oreg_reset " + name + " vector<uint64_t>=[";
            for (std::size_t i=0; i<values->second.size(); ++i) report += (i ? "," : "") + std::to_string(values->second[i]);
            pipeline_debug.push_back(report + "]\n");
            for (int i=0; i<count; ++i) {
                const string placeholder = "__vul_pipeline_reset_" + name + "_" + std::to_string(i);
                const string literal = resetLiteral(width, values->second, i);
                for (auto &line : result.rtl_skeleten_codes) line = identifierReplace(line, placeholder, literal);
            }
        }
        auto end = std::find(result.rtl_skeleten_codes.begin(), result.rtl_skeleten_codes.end(), "endmodule\n");
        if (end == result.rtl_skeleten_codes.end()) throw VulException("Missing RTL endmodule");
        const size_t offset = end - result.rtl_skeleten_codes.begin();
        vector<string> lines{"if (1) begin : __vul_pipeline_" + unit.name + "\n"};
        appendTextAsLines(lines, compiled.rtl_text);
        lines.push_back("end\n");
        if (!release)
            indexSignals(result, lines, offset, "__vul_pipeline_" + unit.name + ".",
                         unit.debug, &compiled, unit.declaration_loc);
        result.rtl_skeleten_codes.insert(end, lines.begin(), lines.end());
        result.rtl_skeleten_debug.insert(result.rtl_skeleten_debug.begin() + offset, lines.size(), {});
        for (auto &line : compiled.debug_codelines) {
            const string prefix = "  rtl_line: ";
            if (line.rfind(prefix, 0) != 0) continue;
            const auto begin = prefix.size();
            const auto end = line.find_first_not_of("0123456789", begin);
            if (end == begin) continue;
            auto relative = std::stoul(line.substr(begin, end - begin));
            if (relative) line.replace(begin, end - begin, std::to_string(relative + offset + 1));
        }
        pipeline_debug.push_back("pipeline: " + unit.name + " latency=" + std::to_string(unit.latency) + " internal_stages=" + std::to_string(unit.latency - 1) + "\n");
        pipeline_debug.insert(pipeline_debug.end(), compiled.debug_codelines.begin(), compiled.debug_codelines.end());
    }
    if (!result.has_logic_submodule || result.logic_hls_codes.empty()) {
        if (!release) finalizeDebug(result);
        LogicRTLResult out; out.debug_codelines = std::move(pipeline_debug); out.output_reset_values = std::move(output_reset_values); return out;
    }

    VulErrorContextGuard rtlzz_err("running RTLzz for logic submodule: " + emission::concreteClassName(module));
    const auto logic_module_name = LogicSubModuleName(emission::concreteClassName(module));
    auto logic_rtl = generateLogicRTLWithRTLzz(logic_hls_filepath, logic_module_name, result.logic_port_bindings, defaults);
    if (!logic_rtl.ok) {
        LogicRTLResult out;
        out.ok = false;
        out.error = sourceDiagnostic(logic_rtl, result.logic_hls_debug, module) +
                    "RTLzz compile failed for '" + logic_module_name + "' in '" +
                    generatedLocation(logic_hls_filepath, logic_rtl) + "': " + logic_rtl.error;
        out.error_debug_codelines = std::move(logic_rtl.error_debug_codelines);
        if (out.error_debug_codelines.empty()) out.error_debug_codelines.push_back(out.error + "\n");
        out.error_signal_debug_text = std::move(logic_rtl.error_signal_debug_text);
        out.error_signal_names = std::move(logic_rtl.error_signal_names);
        return out;
    }

    auto endmodule = std::find(result.rtl_skeleten_codes.begin(),
                               result.rtl_skeleten_codes.end(), "endmodule\n");
    if (endmodule == result.rtl_skeleten_codes.end()) {
        LogicRTLResult out;
        out.ok = false;
        out.error = "RTL module framework is missing endmodule";
        return out;
    }
    vector<string> body_lines;
    body_lines.push_back("\n");
    appendTextAsLines(body_lines, logic_rtl.rtl_text);
    const auto offset = static_cast<size_t>(endmodule - result.rtl_skeleten_codes.begin());
    if (!release)
        indexSignals(result, body_lines, offset, "", result.logic_hls_debug, &logic_rtl);
    result.rtl_skeleten_codes.insert(endmodule, body_lines.begin(), body_lines.end());
    result.rtl_skeleten_debug.insert(result.rtl_skeleten_debug.begin() + offset,
                                     body_lines.size(), {});
    if (!release) finalizeDebug(result);
    const string line_prefix = "  rtl_line: ";
    for (auto &line : logic_rtl.debug_codelines) {
        if (line.rfind(line_prefix, 0) != 0) continue;
        const size_t number_begin = line_prefix.size();
        const size_t number_end = line.find_first_not_of("0123456789", number_begin);
        if (number_end == number_begin) continue;
        const auto relative_line = std::stoul(line.substr(number_begin, number_end - number_begin));
        if (relative_line == 0) continue;
        line.replace(number_begin, number_end - number_begin,
                     std::to_string(relative_line + offset + 1));
    }
    LogicRTLResult out;
    out.output_reset_values = std::move(output_reset_values);
    out.debug_codelines = std::move(pipeline_debug);
    out.debug_codelines.insert(out.debug_codelines.end(), logic_rtl.debug_codelines.begin(), logic_rtl.debug_codelines.end());
    return out;
}

} // namespace rtlgen
