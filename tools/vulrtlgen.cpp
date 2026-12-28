// Copyright (c) 2025 Chino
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

#include "vcpp.hpp"
#include "component/package.hpp"
#include "argparse.hpp"
#include "component_options.hpp"
#include "config_dir.hpp"
#include "pipeline_config.hpp"
#include "output_dir.hpp"
#include "vulir/generation.hpp"

#include <charconv>
#include <filesystem>
#include <iostream>
#include <string>

namespace {
unsigned positiveCount(const std::string& text, const char* option) {
    unsigned value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !value)
        throw VulException(std::string(option) + " requires a positive integer");
    return value;
}
} // namespace

static int runVulRTLGen(int argc, char * argv[]) {

    argparse::ArgumentParser parser("vulrtlgen", "Vul RTL Generator");
    parser.add_argument("-t", "--top")
        .help("sets the .vul top module file")
        .default_value(std::string(""));
    parser.add_argument("-m", "--main")
        .help("sets the .utb TestMain file used to generate a Verilator main cpp")
        .default_value(std::string(""));
    parser.add_argument("-o", "--out")
        .help("sets the output directory for generated code (default: ./rtlout)")
        .default_value(std::string("./rtlout"));
    parser.add_argument("-l", "--lib")
        .help("sets the directory for runtime library files (default: ./vullib)")
        .default_value(std::string("./vullib"));
    addConfigDirectoryOption(parser);
    parser.add_argument("-p", "--project")
        .help("sets the first directory searched for header.uh or header/**/*.uh, before Main/Top PROJECT and the Top directory")
        .default_value(std::string(""));
    parser.add_argument("-j")
        .help("maximum concurrent module processes (default: 1)")
        .default_value(std::string("1"));
    parser.add_argument("-r", "--release")
        .help("emit only hardware RTL, embedding ROM data and omitting debug QUERY ports and logic")
        .default_value(false)
        .implicit_value(true);
    parser.add_argument("--circt")
        .help("emit ordinary and pipeline RTL through the CIRCT HW/Comb/Seq backend")
        .default_value(false)
        .implicit_value(true);
    componentOptions(parser);
    parser.add_argument("--journal")
        .help("instrument TestMain transactions for VUL_RECORD, VUL_CHECK and VUL_REPLAY")
        .default_value(false).implicit_value(true);
    parser.add_argument("--explain")
        .help("explain staged scheduling, WIRE priority, stall sites and possible replayed effects")
        .default_value(false).implicit_value(true);
    parser.add_argument("-f", "--force")
        .help("overwrite a non-empty output directory without prompting")
        .default_value(false)
        .implicit_value(true);
    try {
        parser.parse_args(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "Argument parsing error: " << e.what() << std::endl;
        std::cerr << parser.help().str() << std::endl;
        return 1;
    }

    auto imports = componentImports(parser);
    vulir::BuildOptions options;
    options.events = &std::cout;
    options.release = parser.get<bool>("--release") || imports.target.release;
    options.circt = parser.get<bool>("--circt");
    string top_file = parser.get<std::string>("--top");
    string main_file = parser.get<std::string>("--main");
    options.test_driver = !main_file.empty() && (!options.release || imports.target.release);
    if (imports.target.release && (main_file.empty() || parser.get<bool>("--release")))
        throw VulException("E_ARG: --test-release requires --main and cannot be combined with --release");
    string out_dir = parser.get<std::string>("--out");
    options.journal = parser.get<bool>("--journal");
    if (options.journal && !options.test_driver) throw VulException("E_ARG: --journal requires a TestMain driver (-m)");
    string proj_dir = parser.get<std::string>("--project");
    options.library = parser.get<std::string>("--lib");
    bool force = parser.get<bool>("--force");
    options.processes = positiveCount(parser.get<std::string>("-j"), "-j");
    const auto config_dir = configDirectory(parser, argv[0], out_dir);
    options.config_dir = config_dir;
    // Reject an invalid profile before --force can modify an existing output.
    loadPipelineConfig(config_dir / "pipeline-delays.json");

    if (top_file.empty() && main_file.empty()) {
        std::cerr << "Error: Specify -t/--top, -m/--main, or a TestMain with TOP(...)." << std::endl;
        return 1;
    }
    VulErrorContextGuard _err{"generating project from " + (!proj_dir.empty() ? proj_dir : (main_file.empty() ? top_file : main_file))};
    imports.target.backend = "rtl";
    imports.target.route = options.circt ? "circt" : "native";
    imports.target.release = options.release;
    VulStaticProject project = parseVcppStaticProject(proj_dir, top_file, main_file, imports, VulComponentBackend::RTL, options.library,
                                                      parser.get<bool>("--explain") ? &std::cout : nullptr, options.events);
    vulir::validateRtlDriver(project, options);

    if (parser.get<bool>("--report-only")) {
        if (imports.report.empty()) throw VulException("E_ARG: --report-only requires --report");
        writeComponentReport(imports,project.component_report);
        return 0;
    }

    std::filesystem::path out_path(out_dir);
    imports.validateOutputPath(out_path);
    auto input = vulir::detail::prepare(project, options, imports.target);
    // CLI diagnostics identify the deployed profile. Replays use its logical path.
    input.timingSource = config_dir / "pipeline-delays.json";
    if (!prepareOutputDirectory(out_path, out_dir, force)) {
        return 1;
    }

    writeComponentReport(imports,project.component_report);
    const auto root = std::filesystem::canonical(out_path);
    vulir::statics::generateRtl(input, root);
    vulir::statics::finishRtl(input, root);
    return 0;
}

int main(int argc, char * argv[]) {
    return runComponentGenerator(argc,argv,runVulRTLGen);
}
