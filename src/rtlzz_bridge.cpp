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

#include "rtlzz_bridge.hpp"
#include "pipeline_config.hpp"

#include "errormsg.hpp"

#include "rtlzz.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <unordered_set>
#include <vector>

namespace {

std::string displayModuleName(const std::string &top_function) {
    static const std::string prefix = "LogicSubModule_";
    if (top_function.rfind(prefix, 0) == 0) {
        return top_function.substr(prefix.size());
    }
    return top_function;
}

class ProgressLine {
public:
    explicit ProgressLine(std::string prefix) : prefix_(std::move(prefix)) {}

    ~ProgressLine() {
        finish();
    }

    void update(const std::string &step) {
        const std::string message = prefix_ + step;
        std::cout << '\r' << message;
        if (message.size() < width_) {
            std::cout << std::string(width_ - message.size(), ' ')
                      << '\r' << message;
        }
        std::cout << std::flush;
        width_ = message.size();
        active_ = true;
    }

    void finish() {
        if (active_) {
            std::cout << '\n';
            active_ = false;
        }
    }

private:
    std::string prefix_;
    std::size_t width_ = 0;
    bool active_ = false;
};

std::vector<std::string> collectErrorSignalNames(
    const std::vector<rtlzz::RtlSignalDebugInfo> &signals
) {
    std::vector<std::string> names;
    std::unordered_set<std::string> seen;
    for (const auto &signal : signals) {
        if (signal.signal_name.empty()) {
            continue;
        }
        if (seen.insert(signal.signal_name).second) {
            names.push_back(signal.signal_name);
        }
    }
    return names;
}

} // namespace

RTLzzLogicRTLResult generateLogicRTLWithRTLzz(
    const std::string &source_file,
    const std::string &top_function,
    const std::vector<std::pair<std::string, std::string>> &port_bindings,
    const RTLzzCompileConfig &config
) {
    const auto &pipeline = config.pipeline;
    std::ifstream input(source_file);
    if (!input) {
        RTLzzLogicRTLResult out;
        out.error = "RTLzz failed to open logic source '" + source_file + "'";
        return out;
    }
    std::vector<std::string> source_codelines;
    std::string line;
    while (std::getline(input, line)) {
        source_codelines.push_back(line + "\n");
    }
    if (!input.eof()) {
        RTLzzLogicRTLResult out;
        out.error = "RTLzz failed to read logic source '" + source_file + "'";
        return out;
    }

    rtlzz::CompileOptions options;
    std::filesystem::path source_path(source_file);
    options.source_name = source_file;
    options.source_codelines = std::move(source_codelines);
    options.vullib_dir = config.lib_include_dir;
    options.top_function = top_function;
    options.rtl_module_body = true;
    options.use_circt = config.use_circt;
    options.register_stages = pipeline.register_stages;
    options.decomp = pipeline.decomp;
    if (pipeline.timing) {
        options.delay_model = pipeline.timing->delays;
        options.timing_relaxation_ratio = pipeline.timing->relaxation;
    }
    options.port_stages = pipeline.port_stages;
    options.input_valid_name = pipeline.input_valid_name;
    options.output_valid_name = pipeline.output_valid_name;
    options.reset_enabled = pipeline.reset_enabled;
    options.reset_name = "__vul_pipeline_rstn";
    options.input_reset_values = pipeline.input_reset_values;
    options.clock_name = "__vul_pipeline_clk";
    options.rtl_port_bindings = port_bindings;
    options.unroll_limit = config.unroll_limit;
    options.clang_args.push_back("-std=c++20");
    options.rtl_debug = (config.release || pipeline.reset_probe) ? rtlzz::RtlDebugMode::None : rtlzz::RtlDebugMode::TextAndStructured;
    const std::string module_name = displayModuleName(top_function);
    std::unique_ptr<ProgressLine> progress_line;
    if (config.progress_callback) {
        options.progress_callback = config.progress_callback;
    } else {
        progress_line = std::make_unique<ProgressLine>("[vulrtlgen] module " + module_name + ": ");
        options.progress_callback = [&progress_line](const std::string &step) {
            progress_line->update(step);
        };
    }

    const auto source_parent = source_path.parent_path();
    if (!source_parent.empty()) {
        options.include_dirs.push_back(source_parent.string());
    }

    auto result = pipeline.reset_probe ? rtlzz::compileToBeir(std::move(options)) : rtlzz::compileToRtl(std::move(options));
    if (progress_line) progress_line->finish();
    RTLzzLogicRTLResult out;
    const auto input_path = std::filesystem::absolute(source_path).lexically_normal();
    auto inSource = [&](const rtlzz::SourceLoc &loc) {
        return loc.line > 0 && !loc.file.empty() &&
               (loc.file == input_path || std::filesystem::absolute(loc.file).lexically_normal() == input_path);
    };
    if (!result.ok()) {
        out.error = result.error;
        if (result.error_loc && inSource(*result.error_loc)) {
            out.error_line = result.error_loc->line;
            if (result.error_loc->column > 0) out.error_column = result.error_loc->column;
        }
        out.error_debug_codelines = std::move(result.error_debug_codelines);
        out.error_signal_debug_text = std::move(result.error_signal_debug_text);
        out.error_signal_names = collectErrorSignalNames(result.error_signal_debug_signals);
        return out;
    }

    std::ostringstream output;
    for (const auto &output_line : result.output_codelines) {
        output << output_line;
        if (!output_line.empty() && output_line.back() != '\n') {
            output << '\n';
        }
    }
    if (result.pipeline_report) out.output_reset_values = result.pipeline_report->output_reset_values;
    out.ok = true;
    out.rtl_text = output.str();
    out.debug_codelines = std::move(result.debug_codelines);
    std::map<std::string, std::string> bindings(port_bindings.begin(), port_bindings.end());
    for (const auto &signal : result.debug_signals) {
        std::vector<uint32_t> lines;
        auto add = [&](const rtlzz::SourceLoc &loc) {
            if (inSource(loc)) lines.push_back(loc.line);
        };
        for (const auto &loc : signal.origin_locs) add(loc);
        for (const auto &loc : signal.primary_locs) add(loc);
        if (signal.decl_loc) add(*signal.decl_loc);
        for (const auto &loc : signal.related_locs) add(loc);
        auto record = [&](const std::string &name) {
            auto &dest = out.signal_lines[name];
            dest.insert(dest.end(), lines.begin(), lines.end());
        };
        if (signal.rtl_line > 0) record(signal.signal_name);
        for (const auto &alias : signal.rtl_aliases) record(alias);
        if (!signal.rtl_port_name.empty()) {
            record(signal.rtl_port_name);
            if (config.use_circt && signal.port_element_index >= 0)
                record(signal.rtl_port_name + "_" + std::to_string(signal.port_element_index));
            if (auto it = bindings.find(signal.port_name); it != bindings.end()) {
                auto &dest = out.binding_lines[it->second];
                dest.insert(dest.end(), lines.begin(), lines.end());
            }
        }
    }
    if (pipeline.timing && !config.release && result.pipeline_report) {
        const auto& timing = *pipeline.timing;
        out.debug_codelines.push_back("pipeline delay_model=" + timing.source.string() +
            " timing_relaxation_ratio=" + std::to_string(timing.relaxation) + "\n");
    }
    if (result.pipeline_report && !result.pipeline_report->stage_delays.empty()) {
        const auto &r = *result.pipeline_report;
        if (pipeline.decomp && pipeline.register_stages > 0) {
            out.debug_codelines.push_back("pipeline decomp=1 intact_delay=" + std::to_string(r.intact_delay)
                + " rewrites=" + std::to_string(r.decompositions.size()) + "\n");
            for (const auto &plan : r.decompositions)
                out.debug_codelines.push_back("pipeline decomp " + plan + "\n");
        }
        out.debug_codelines.push_back("pipeline baseline_delay=" + std::to_string(r.baseline_delay) + " allowed_delay=" + std::to_string(r.allowed_delay) + " final_delay=" + std::to_string(r.final_delay) + " baseline_register_bits=" + std::to_string(r.baseline_register_bits) + " register_bits=" + std::to_string(r.register_bits) + "\n");
        for (size_t i = 0; i < r.stage_delays.size(); ++i) out.debug_codelines.push_back("pipeline stage=" + std::to_string(i) + " delay=" + std::to_string(r.stage_delays[i]) + "\n");
    }
    return out;
}
