#include "driver_headers.hpp"
#include "capture_bridge.hpp"
#include "component/generator_detail.hpp"
#include "cxx_compiler.hpp"
#include "driver_contract.hpp"
#include "names.hpp"
#include "module/instance.hpp"
#include "vulir/project.hpp"

#include <algorithm>
#include <cctype>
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
    // A quoted include searches the including file's directory first. An
    // explicitly bound sibling can therefore also arrive by its source path.
    if (auto bound = sources.find(name); bound != sources.end() &&
        fs::absolute(bound->second).lexically_normal() == fs::absolute(source).lexically_normal())
        return;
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

// Mirror the names visible to __has_include in the temporary output tree.
// Only paths in Sources can become driver inputs. No generated placeholder,
// component or runtime file is copied into the private header collection.
void writeProbe(const fs::path &stage, const string &name, const driver::Lines &lines) {
    checkName(name);
    const auto dest = stage / name;
    if (fs::exists(dest)) reject("Conflicting driver header " + name);
    fs::create_directories(dest.parent_path());
    std::ofstream file;
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(dest);
    for (const auto &line : lines) file << line << (line.ends_with('\n') ? "" : "\n");
    file.close();
}

// BuildSnapshot predates the Static instance table. Only array elements
// can share a declaration with more than one concrete parent type.
Json legacyInstances(const VulStaticProject &project, const Nodes &nodes) {
    if (std::none_of(nodes.begin(), nodes.end(), [](const auto &node) {
            return !node->instance_array_indices.empty();
        })) return {};
    Json doc{{"target", {{"route", "sim"}}}, {"instances", Json(nodes.size(), Json::object())}};
    auto &rows = doc.at("instances");
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto &assets = rows[i]["assets"] = Json::object();
        for (const auto &rom : nodes[i]->roms) assets[rom.slot] = rom.resource->output;
    }
    captureDefinitions(doc, project, nodes);
    captureTree(doc, project, nodes);
    return std::move(rows);
}

void simProbe(const VulStaticProject &project, const fs::path &stage, bool journal, bool testApi,
              const Json *instances) {
    driver::Lines header{"#pragma once"};
    driver::appendProjectIncludes(header);
    header.insert(header.end(), project.global_helper_codes.begin(), project.global_helper_codes.end());
    if (testApi) header.push_back(driver::testApi);
    writeProbe(stage, driver::projectHeader, header);

    // Preserve first occurrence per variant and the include order within
    // each shared declaration. A shared child of different parent variants
    // introduces <variant> before its own model headers.
    const auto nodes = preorder(project);
    const auto legacy = instances ? Json{} : legacyInstances(project, nodes);
    const auto &rows = instances ? *instances : legacy;
    struct Group {
        const VulStaticModuleInstance *module;
        std::set<uint32_t> parents;
    };
    std::map<std::pair<string, uint32_t>, size_t> ids;
    vector<Group> groups;
    std::map<const VulStaticModuleInstance *, uint32_t> variants;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto &node = nodes[i];
        const auto variant = rows.empty() ? 0u : rows.at(i).at("variant").get<uint32_t>();
        variants.emplace(node.get(), variant);
        const auto path = simDeclPath(node->normalizedInstancePath());
        auto [it, first] = ids.emplace(std::make_pair(path, variant), groups.size());
        if (first) groups.push_back({node.get(), {}});
        if (i) groups[it->second].parents.insert(variants.at(node->requireParent().get()));
    }
    std::map<string, driver::Lines> declarations;
    for (const auto &[module, parents] : groups) {
        const auto path = module->normalizedInstancePath();
        auto &decl = declarations[simDeclPath(path)];
        if (decl.empty()) {
            decl.push_back("#pragma once");
            writeProbe(stage, simImplPath(path), {"#pragma once"});
        }
        driver::appendDeclarationIncludes(decl, parents.size() > 1, module->maxRequestPipelineLatency() > 1,
                                          module->simulation_headers);
        Paths children;
        for (const auto &child : module->children) {
            const auto name = simDeclPath(child->normalizedInstancePath());
            if (children.insert(name).second) decl.push_back(driver::include(name));
        }
        if (!module->async_ports.empty() || !module->async_queues.empty())
            decl.push_back(driver::include("queues/asyncqueue.hpp"));
        decl.insert(decl.end(), module->helper_codes.begin(), module->helper_codes.end());
    }
    for (const auto &[name, lines] : declarations) writeProbe(stage, name, lines);

    const auto harness = simDeclPath(project.sim_top->normalizedInstancePath());
    driver::Lines body{"#pragma once"};
    driver::appendSimPrelude(body, journal, simDeclPath(project.top_module_instance->normalizedInstancePath()));
    driver::appendPrivateIncludes(body, project.test_harness.includedHeaders);
    writeProbe(stage, harness, body);
    writeProbe(stage, driver::simMain, {"#pragma once", driver::include(harness)});
}

void rtlProbe(const VulStaticProject &project, const fs::path &stage, bool testApi, bool withVerilator) {
    const auto model = driver::rtlClass(project.top_module_instance->definitionBase());
    const auto header = driver::rtlHeader(model);
    const auto prefix = string(driver::rtlObjects) + "/";
    // Verilator's primary model header defines its guard before any user
    // headers. Model declarations have no other preprocessor side effects.
    string guard = "VERILATED_" + model + "_H_";
    for (auto &ch : guard) ch = std::toupper(static_cast<unsigned char>(ch));
    writeProbe(stage, prefix + header, {"#ifndef " + guard, "#define " + guard, "#endif"});
    driver::Lines body;
    driver::appendRtlPrelude(body, model, withVerilator);
    if (testApi) body.push_back(driver::testApi);
    body.insert(body.end(), project.global_helper_codes.begin(), project.global_helper_codes.end());
    driver::appendPrivateIncludes(body, project.test_harness.includedHeaders);
    writeProbe(stage, driver::rtlMain, body);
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
                 const fs::path &sourceFile, const vector<string> &flags, Sources &sources) {
    // Match the C++20 driver and its output-root include path. Do not let
    // CPATH turn an unbound private dependency into a host-provided header.
    // Dependency-only -MM can suppress missing angled includes. Run the
    // actual preprocessor and collect its non-system dependencies alongside.
    const auto compiler = cxxCompiler();
    vector<string> args{"env", "-u", "CPATH", "-u", "CPLUS_INCLUDE_PATH", "-u", "DEPENDENCIES_OUTPUT",
                        "-u", "SUNPRO_DEPENDENCIES", "--", compiler, driver::standard, "-fno-caret-diagnostics",
                        "-E", "-o", "/dev/null", "-MMD", "-MP", "-MF", "driver.d"};
    args.insert(args.end(), flags.begin(), flags.end());
    args.insert(args.end(), {"-I", stage.string()});
    for (const auto &root : roots) args.insert(args.end(), {"-I", root.string()});
    args.push_back(sourceFile.string());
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
        if (sources.contains(name)) names.insert(name);
    }
    if (deps.bad()) reject("Cannot read driver dependency list");
    return names;
}
} // namespace

std::set<string> captureDriverHeaders(const VulStaticProject &project, const BuildOptions &options,
                                      const fs::path &stage, bool sim, const Paths &runtime,
                                      const Json *instances) {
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
        const fs::path name = path.substr(7);
        const bool standalone = name.extension() == ".cpp" || name.extension() == ".sv";
        const auto dest = stage / (standalone ? name.filename() : name);
        fs::create_directories(dest.parent_path());
        fs::copy_file(fs::path(options.library) / name, dest);
    }
    for (const auto &name : includes) checkName(name);
    const auto work = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
    const bool testApi = runtime.contains("vullib/vul_test.hpp");
    vector<string> flags;
    if (sim) {
        flags.push_back(driver::simOptimization(options.release));
        simProbe(project, stage, options.journal, testApi, instances);
    } else {
        flags = {driver::rtlOptimization, "-I", (stage / driver::rtlObjects).string()};
        for (const auto *macro : driver::rtlMacros) flags.push_back(string("-D") + macro);
        const auto verilator = verilatorInclude(*work);
        if (!verilator.empty())
            flags.insert(flags.end(), {"-isystem", verilator.string(), "-isystem", (verilator / "vltstd").string()});
        rtlProbe(project, stage, testApi, !verilator.empty());
    }
    // A file at the output root wins quoted lookup over obj_dir. Reserve
    // both spellings of the Verilator model, including for inferred inputs.
    const auto model = sim ? string{} : driver::rtlHeader(driver::rtlClass(project.top_module_instance->definitionBase()));
    if (!sim && options.driver_headers.contains(model)) reject("Conflicting driver header " + model);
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

    const auto sourceFile = stage / (sim ? "main.cpp" : driver::rtlMain);
    const auto names = preprocess(*work, stage, roots, sourceFile, flags, sources);
    if (!sim && names.contains(model)) reject("Conflicting driver header " + model);
    for (const auto &[name, _] : options.driver_headers)
        if (!names.contains(name))
            reject("Unused driver header binding " + name +
                   ". For a compile-time condition unavailable during capture, also test "
                   "__has_include(<" + name + ">) in an active driver header.");
    // Re-run with only the exact output tree. This rejects absolute source
    // references and any include search that could not be reproduced offline.
    if (!names.empty() && names != preprocess(*work, stage, {}, sourceFile, flags, sources))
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
