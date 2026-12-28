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
#include "vulir/generation.hpp"

#include "argparse.hpp"
#include "component_options.hpp"
#include "config_dir.hpp"
#include "output_dir.hpp"

#include <filesystem>
#include <iostream>
#include <string>

static int runVulSimGen(int argc, char * argv[]) {

    argparse::ArgumentParser parser("vulsimgen", "VulSim Simulation Generator V1.0");
    parser.add_argument("-t", "--top")
        .help("sets a .vul top module, overriding TOP(...) in the .utb test file")
        .default_value(std::string(""));
    parser.add_argument("-m", "--main")
        .help("sets the .utb main test file for test case generation")
        .default_value(std::string(""))
        .required();
    parser.add_argument("-p", "--project")
        .help("sets the first directory searched for header.uh or header/**/*.uh, before Main/Top PROJECT and the Top directory")
        .default_value(std::string(""));
    parser.add_argument("-o", "--out")
        .help("sets the output directory for generated code (default: ./simout)")
        .default_value(std::string("./simout"));
    parser.add_argument("-l", "--lib")
        .help("sets the directory for runtime library files (default: ./vullib)")
        .default_value(std::string("./vullib"));
    addConfigDirectoryOption(parser);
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
    parser.add_argument("-T", "--tracefile")
        .help("tracing signal matcher file for generating tracing code (optional)")
        .default_value(std::string(""));
    parser.add_argument("--trace")
        .help("tracing signal matcher strings seperated by commas (optional)")
        .default_value(std::string(""));
    parser.add_argument("-B", "--breakfile")
        .help("breakpoint description file, one breakpoint expression per line (optional)")
        .default_value(std::string(""));
    parser.add_argument("--break")
        .help("breakpoint expression string joined by && inside one breakpoint (optional)")
        .default_value(std::string(""));
    parser.add_argument("--breakcycles")
        .help("number of recent cycles buffered for breakpoint waveform dump")
        .scan<'u', uint64_t>()
        .default_value(uint64_t(64));
    parser.add_argument("--dynamic")
        .help("generate dynamic simulation code instead of static code")
        .default_value(false)
        .implicit_value(true);
    
    try {
        parser.parse_args(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "Argument parsing error: " << e.what() << "\n" << parser.help().str() << std::endl;
        return 1;
    }

    const auto top_file = parser.get<std::string>("--top");
    const auto main_file = parser.get<std::string>("--main");
    const auto proj_dir = parser.get<std::string>("--project");
    const auto out_dir = parser.get<std::string>("--out");
    const auto imports = componentImports(parser);
    const std::filesystem::path out_path(out_dir);
    configDirectory(parser, argv[0], out_path); // Validate the reserved simulation configuration path.

    if (main_file.empty()) {
        throw VulException("A .utb Main test file must be specified with -m/--main");
    }
    const std::filesystem::path main_path(main_file);
    vulir::BuildOptions options;
    options.events = &std::cout;
    options.test_driver = true;
    options.library = parser.get<std::string>("--lib");
    options.program = main_path.stem().string();
    options.trace_file = parser.get<std::string>("--tracefile");
    options.trace_line = parser.get<std::string>("--trace");
    options.break_file = parser.get<std::string>("--breakfile");
    options.break_line = parser.get<std::string>("--break");
    options.break_cycles = parser.get<uint64_t>("--breakcycles");
    options.journal = parser.get<bool>("--journal");
    options.release = imports.target.release;

    VulErrorContextGuard _err{"generating project from " + main_path.parent_path().string()};
    auto project = parseVcppStaticProject(
        proj_dir, top_file, main_path.string(), imports, VulComponentBackend::Simulation,
        options.library, parser.get<bool>("--explain") ? &std::cout : nullptr, options.events);
    if (parser.get<bool>("--report-only")) {
        if (imports.report.empty()) throw VulException("E_ARG: --report-only requires --report");
        writeComponentReport(imports, project.component_report);
        return 0;
    }

    imports.validateOutputPath(out_path);
    const auto input = vulir::detail::prepare(project, options, imports.target);
    if (!prepareOutputDirectory(out_path, out_dir, parser.get<bool>("--force"))) return 1;
    writeComponentReport(imports, project.component_report);
    vulir::statics::generateSim(input, out_path);
    return 0;
}

int main(int argc, char * argv[]) {
    return runComponentGenerator(argc,argv,runVulSimGen);
}
