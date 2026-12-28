#include "capture_inputs.hpp"
#include "stringop.hpp"
#include <fstream>
#include <sstream>

namespace vulir {

ObservationPlan resolveObservation(const VulStaticProject &project, const EmitOptions &options) {
    const auto &trace_file = options.trace_file;
    const auto &trace_line = options.trace_line;
    const auto &break_file = options.break_file;
    const auto &break_line = options.break_line;
    vector<VulTraceMatcher> trace_matchers;
    if (!trace_file.empty()) {
        VulErrorContextGuard _err("parsing trace matcher file: " + trace_file);

        std::filesystem::path trace_path(trace_file);
        if (!std::filesystem::exists(trace_path) || !std::filesystem::is_regular_file(trace_path)) {
            throw VulException("Trace matcher file does not exist: " + trace_file);
        }
        // parse trace matcher file
        // each line is a matcher string
        std::ifstream trace_file_stream(trace_path.string());
        if (!trace_file_stream.is_open()) {
            throw VulException("Failed to open trace matcher file: " + trace_file);
        }
        string line;
        while (std::getline(trace_file_stream, line)) {
            // skip empty lines and lines starting with # or //
            uint64_t commentpos = 0;
            if ((commentpos = line.find('#')) != string::npos) {
                line = line.substr(0, commentpos);
            }
            if ((commentpos = line.find("//")) != string::npos) {
                line = line.substr(0, commentpos);
            }
            line = stringop::trim(line);
            if (line.empty()) {
                continue;
            }
            trace_matchers.push_back(parseTraceMatcher(line));
        }
    }
    if (!trace_line.empty()) {
        // parse trace matcher line
        // each matcher string is separated by a comma
        VulErrorContextGuard _err("parsing trace matcher");

        std::stringstream ss(trace_line);
        string matcher_str;
        while (std::getline(ss, matcher_str, ',')) {
            matcher_str = stringop::trim(matcher_str);
            if (matcher_str.empty()) {
                continue;
            }
            trace_matchers.push_back(parseTraceMatcher(matcher_str));
        }
    }

    auto trace_table = parseTraceOptions(project, trace_matchers);

    if ((!break_file.empty() || !break_line.empty()) && trace_matchers.empty()) {
        throw VulException("Breakpoints require tracing to be enabled with --trace or --tracefile");
    }

    std::vector<VulBreakPointSpec> break_specs;
    if (!break_file.empty() || !break_line.empty()) {
        VulErrorContextGuard _err("parsing breakpoint descriptions");
        break_specs = parseBreakSpecs(break_file, break_line, collectBreakTargets(project, trace_table));
        if (options.break_cycles == 0) {
            throw VulException("Breakpoint history cycles must be greater than 0");
        }
    }

    return {!trace_matchers.empty(), std::move(trace_table), std::move(break_specs), options.break_cycles};
}

vector<CapturedUnit> copyCompilationInputs(const VulStaticProject &project,
                                           const std::filesystem::path &output) {
    vector<CapturedUnit> units;
    for (const auto &[name, files] : project.used_components) {
        if (files.sources.empty() && files.support.empty()) continue;
        const auto &package = *project.components.at(name);
        package.copyFiles(files, output);
        const auto root = package.outputPath();
        auto &unit = units.emplace_back();
        unit.component_dir = root.generic_string();
        if (!files.sources.empty() && files.sources.front().extension() != ".cpp")
            unit.include_dirs.push_back(root.generic_string());
        for (const auto &file : files.sources)
            unit.sources.push_back((root / file).generic_string());
        for (const auto &file : files.support)
            unit.support.push_back((root / file).generic_string());
    }
    return units;
}

} // namespace vulir
