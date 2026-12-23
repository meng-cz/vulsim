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

#include <string>
#include <vector>
#include <utility>
#include <functional>
#include <map>
#include <cstdint>

struct RTLzzLogicRTLResult {
    bool ok = false;
    std::string rtl_text;
    std::vector<std::string> debug_codelines;
    // Emitted identifier -> generated C++ lines, including port aliases.
    std::map<std::string, std::vector<uint32_t>> signal_lines;
    std::map<std::string, std::vector<uint32_t>> binding_lines;
    std::string error;
    // One-based coordinates in this generated translation unit only.
    uint32_t error_line = 0, error_column = 0;
    std::vector<std::string> error_debug_codelines;
    std::string error_signal_debug_text;
    std::vector<std::string> error_signal_names;
    std::map<std::string, std::vector<std::uint64_t>> output_reset_values;
};

struct PipelineTimingConfig;

struct RTLzzPipelineConfig {
    const PipelineTimingConfig* timing = nullptr;
    int register_stages = 0;
    bool decomp = false;
    bool reset_enabled = false;
    bool reset_probe = false;
    std::map<std::string, std::vector<std::uint64_t>> input_reset_values;
    std::string input_valid_name, output_valid_name;
    std::map<std::string, int> port_stages;
};

struct RTLzzCompileConfig {
    std::string lib_include_dir;
    int unroll_limit = 1024;
    bool release = false;
    bool use_circt = false;
    std::function<void(const std::string &)> progress_callback;
    RTLzzPipelineConfig pipeline;
};

RTLzzLogicRTLResult generateLogicRTLWithRTLzz(
    const std::string &source_file,
    const std::string &top_function,
    const std::vector<std::pair<std::string, std::string>> &port_bindings,
    const RTLzzCompileConfig &config
);
