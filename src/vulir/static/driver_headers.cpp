#include "driver_headers.hpp"
#include "component/generator_detail.hpp"
#include "cxx_compiler.hpp"
#include "module/instance.hpp"
#include "vulir/project.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace vulir::statics {
namespace {
namespace fs = std::filesystem;
using Paths = std::set<string>;
using Sources = std::map<string, fs::path>;

[[noreturn]] void reject(string reason, ErrorCode code = ErrorCode::IR_HEADER) {
    raiseDiagnostic(failure(code, std::move(reason), "/driver/headers"));
}

void checkName(const string &name) {
    const fs::path path(name);
    if (name.empty() || name.find_first_of("<>\\\r\n") != string::npos || name.find('\0') != string::npos ||
        path.has_root_path() || path.generic_string() != name || path.filename().empty() ||
        std::find(path.begin(), path.end(), ".") != path.end() ||
        std::find(path.begin(), path.end(), "..") != path.end())
        reject("Invalid header path " + name);
}

void copyHeader(const fs::path &source, const fs::path &stage, const string &name, Sources &sources) {
    checkName(name);
    if (!fs::is_regular_file(source))
        reject("Missing driver header " + source.string(), ErrorCode::IR_NOT_FOUND);
    if (fs::canonical(source) != fs::absolute(source).lexically_normal())
        reject("Symbolic link in driver header " + source.string());
    const auto dest = stage / name;
    fs::create_directories(dest.parent_path());
    if (fs::exists(dest)) reject("Conflicting driver header " + name);
    fs::copy_file(source, dest);
    sources.emplace(name, source);
}

// A generation-only host may lack Verilator. Use the installed headers when
// present, without requiring an external query for every server request.
fs::path verilatorInclude(const fs::path &work) {
    if (const auto *root = std::getenv("VERILATOR_ROOT"); root && *root) {
        auto include = fs::absolute(root) / "include";
        if (fs::is_regular_file(include / "verilated.h")) return include;
    }
    static const fs::path installed = [&]() -> fs::path {
        const auto log = work / "verilator-root";
        try {
            vulcomponent::detail::runProcess({"verilator", "--getenv", "VERILATOR_ROOT"}, work, 10, log);
        } catch (const VulException &) {
            return {};
        }
        std::ifstream input(log);
        string root;
        if (!std::getline(input, root) || !fs::path(root).is_absolute()) return {};
        auto include = fs::path(root) / "include";
        return fs::is_regular_file(include / "verilated.h") ? include : fs::path{};
    }();
    return installed;
}

// -MP emits one phony make target per dependency (including files whose
// names contain spaces). Read those records, never the source directives.
string unquoteTarget(std::string_view target) {
    string path;
    for (size_t i = 0; i < target.size(); ++i) {
        if (i + 1 < target.size() && ((target[i] == '$' && target[i+1] == '$') ||
                                     (target[i] == '\\' && (target[i+1] == ' ' || target[i+1] == '\t' ||
                                                             target[i+1] == '#')))) ++i;
        path += target[i];
    }
    return path;
}

Paths preprocess(const fs::path &work, const fs::path &stage, const vector<fs::path> &roots,
                 const Paths &runtime, const vector<string> &flags, Sources &sources) {
    // Match the C++20 driver and its output-root include path. Do not let
    // CPATH turn an unbound private dependency into a host-provided header.
    // Dependency-only -MM can suppress missing angled includes. Run the
    // actual preprocessor and collect its non-system dependencies alongside.
    const auto compiler = cxxCompiler();
    vector<string> args{"env", "-u", "CPATH", "-u", "CPLUS_INCLUDE_PATH", "-u", "DEPENDENCIES_OUTPUT",
                        "-u", "SUNPRO_DEPENDENCIES", "--", compiler, "-std=c++20", "-fno-caret-diagnostics",
                        "-E", "-o", "/dev/null", "-MMD", "-MP", "-MF", "driver.d", "-I", stage.string()};
    args.insert(args.end(), flags.begin(), flags.end());
    for (const auto &root : roots) args.insert(args.end(), {"-I", root.string()});
    args.push_back("driver.cpp");
    const auto log = work / "driver.log";
    try {
        vulcomponent::detail::runProcess(std::move(args), work, 60, log);
    } catch (const std::exception &error) {
        std::ifstream input(log);
        string diagnostic(std::istreambuf_iterator<char>{input}, {});
        reject("Driver preprocessing failed (" + compiler + "): " + error.what() + "\n" + diagnostic,
               ErrorCode::IR_NOT_FOUND);
    }
    std::ifstream deps(work / "driver.d");
    string line;
    do {
        if (!std::getline(deps, line)) reject("Missing driver dependency list");
    } while (line.ends_with('\\'));
    Paths names;
    while (std::getline(deps, line)) {
        if (!line.ends_with(':')) reject("Invalid driver dependency record");
        line.pop_back();
        const fs::path source(unquoteTarget(line));
        auto name = source.lexically_normal().lexically_relative(stage).generic_string();
        if (name.starts_with("../") || name.empty()) {
            bool found = false;
            for (const auto &root : roots) {
                auto relative = source.lexically_normal().lexically_relative(root).generic_string();
                if (relative.empty() || relative.starts_with("../")) continue;
                copyHeader(source, stage, relative, sources);
                name = relative;
                found = true;
                break;
            }
            if (!found) reject("Driver header outside declared roots: " + source.string());
        }
        checkName(name);
        if (!runtime.contains("vullib/" + name)) names.insert(name);
    }
    if (deps.bad()) reject("Cannot read driver dependency list");
    return names;
}
} // namespace

std::set<string> captureDriverHeaders(const VulStaticProject &project, const BuildOptions &options,
                                      const fs::path &stage, bool sim, const Paths &runtime) {
    const auto &includes = project.test_harness.includedHeaders;
    if (includes.empty() && options.driver_headers.empty()) return {};
    Sources sources;
    vector<fs::path> roots;
    auto addRoot = [&](const fs::path &path) {
        if (path.empty() || !fs::is_directory(path)) return;
        auto root = fs::canonical(path);
        if (std::find(roots.begin(), roots.end(), root) == roots.end()) roots.push_back(root);
    };
    for (const auto &path : runtime) {
        const auto name = path.substr(7);
        if (name.ends_with(".cpp") || name.ends_with(".sv")) continue;
        fs::create_directories((stage / name).parent_path());
        fs::copy_file(fs::path(options.library) / name, stage / name);
    }
    for (const auto &[name, source] : options.driver_headers) {
        copyHeader(source, stage, name, sources);
        addRoot(fs::absolute(source).parent_path());
    }
    if (!options.driver_header_root.empty()) addRoot(options.driver_header_root);
    else {
        if (project.sim_top && !project.sim_top->filepath.empty())
            addRoot(fs::path(project.sim_top->filepath).parent_path());
        addRoot(project.project_dir_path);
    }

    // Keep probe files outside every include directory. Process all root
    // headers in one TU so macros from preceding headers remain visible.
    const auto work = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
    vector<string> flags;
    if (sim) flags.push_back(options.release ? "-O3" : "-O2");
    else {
        // Default --cc --exe --build flags for our non-tracing driver. These
        // macros are defined to zero, so #ifdef and #if behave differently.
        flags = {"-Os", "-DVM_COVERAGE=0", "-DVM_SC=0", "-DVM_TRACE=0",
                 "-DVM_TRACE_FST=0", "-DVM_TRACE_VCD=0"};
    }
    const auto verilator = sim ? fs::path{} : verilatorInclude(*work);
    if (!verilator.empty())
        flags.insert(flags.end(), {"-isystem", verilator.string(), "-isystem", (verilator / "vltstd").string()});
    std::ofstream probe;
    probe.exceptions(std::ios::badbit | std::ios::failbit);
    probe.open(*work / "driver.cpp");
    if (sim && options.journal) probe << "#include \"runtime/journal.hpp\"\n";
    if (sim) probe << "#include <cassert>\n#include \"common.h\"\n";
    else probe << "#include <array>\n#include <cassert>\n#include <cstddef>\n#include <cstdint>\n"
                  "#include <cstdlib>\n#include <type_traits>\n";
    probe << "#include \"fixint.hpp\"\n";
    if (!verilator.empty()) probe << "#include \"verilated.h\"\n";
    if (runtime.contains("vullib/vul_test.hpp")) probe << "#include \"vul_test.hpp\"\n";
    for (const auto &line : project.global_helper_codes) probe << line << (line.ends_with('\n') ? "" : "\n");
    if (sim) probe << "#include \"vullib.h\"\n";
    for (const auto &name : includes) {
        checkName(name);
        probe << "#include <" << name << ">\n";
    }
    probe.close();

    const auto names = preprocess(*work, stage, roots, runtime, flags, sources);
    for (const auto &[name, _] : options.driver_headers)
        if (!names.contains(name)) reject("Unused driver header binding " + name);
    // Re-run with only the exact output tree. This rejects absolute source
    // references and any include search that could not be reproduced offline.
    if (!names.empty() && names != preprocess(*work, stage, {}, runtime, flags, sources))
        reject("Driver header dependencies changed after isolation", ErrorCode::IR_STALE);
    for (const auto &[name, source] : sources) {
        std::ifstream original(source, std::ios::binary), captured(stage / name, std::ios::binary);
        using Bytes = std::istreambuf_iterator<char>;
        if (!original || !captured || !std::equal(Bytes(original), Bytes(), Bytes(captured), Bytes()) ||
            fs::status(source).permissions() != fs::status(stage / name).permissions())
            reject("Driver header changed during capture: " + name, ErrorCode::IR_STALE);
    }
    return names;
}
} // namespace vulir::statics
