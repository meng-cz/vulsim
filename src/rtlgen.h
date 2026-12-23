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

#include "errormsg.hpp"
#include "module/common.hpp"

#include <functional>
#include <map>

#include "bundlelib.h"
#include "configlib.h"

struct VulStaticModuleInstance;
struct VulStaticProject;

struct PipelineTimingConfig;

namespace rtlgen {

inline string LogicSubModuleName(const ModuleName &module_name) {
    return "LogicSubModule_" + module_name;
}

enum class PipelineKind { Compute, Transactional };

struct PipelineRTLUnit {
    PipelineKind kind = PipelineKind::Compute;
    std::map<string, int> port_stages;
    string name, top_function;
    string input_valid_name, output_valid_name;
    int latency = 1;
    bool decomp = false;
    VulDebugLoc declaration_loc;
    vector<string> source, reset_source;
    string reset_top;
    std::map<string, pair<int, int>> output_shapes;
    VulDebugLocs debug;
    vector<pair<string, string>> bindings;
};

struct SignalTrace {
    uint32_t rtl_line = 0;
    string relation = "source";
    VulDebugLocs locations;
};

struct RTLGenResult {
    std::map<string, SignalTrace> signal_traces;
    vector<PipelineRTLUnit> pipelines;
    bool has_logic_submodule = true;
    vector<string> config_header;
    vector<string> logic_hls_codes;
    vector<pair<string, string>> logic_port_bindings;
    VulDebugLocs logic_hls_debug;
    VulDebugLines logic_hls_debug_lines;
    vector<string> rtl_skeleten_codes;
    VulDebugLocs rtl_skeleten_debug;
    VulDebugLines rtl_skeleten_debug_lines;
    vector<string> resource_files; // additional resource files needed by ROM
};

struct LogicRTLResult {
    bool ok = true;
    vector<string> debug_codelines;
    string error;
    vector<string> error_debug_codelines;
    string error_signal_debug_text;
    vector<string> error_signal_names;
    // OREG names -> little-endian packed limbs, concatenated per array element.
    std::map<string, vector<std::uint64_t>> output_reset_values;
};

RTLGenResult genModuleRTL(
    const VulStaticModuleInstance &module,
    const VulStaticConfigLib &configlib,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &global_helper_codes,
    bool release = false,
    const string &project_dir = ".",
    const VulDebugLocs &global_helper_debug = {}
);

LogicRTLResult appendLogicRTL(
    RTLGenResult &result,
    const VulStaticModuleInstance &module,
    const string &logic_hls_filepath,
    const string &lib_include_dir,
    int unroll_limit = 1024,
    bool release = false,
    bool use_circt = false,
    std::function<void(const std::string &)> progress_callback = {},
    const PipelineTimingConfig* timing = nullptr
);

vector<string> genVerilatorTestMainCpp(
    const VulStaticProject &project,
    const string &top_verilator_class_name = "",
    VulDebugLines *source_map = nullptr,
    bool journal = false
);

} // namespace rtlgen
