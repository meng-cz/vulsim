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

#include "emission/names.hpp"
#include "vulir/emission.hpp"

#include "vulir/emission_inputs.hpp"
#include "component_debug.hpp"
#include "cxx_compiler.hpp"
#include "driver_contract.hpp"
#include "debugmap.hpp"
#include "emission/groups.hpp"
#include "module/instance.hpp"
#include "emission_project.hpp"
#include "resource_utils.hpp"
#include "simgen.h"
#include "stringop.hpp"
#include "trace.hpp"
#include "vullib.hpp"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace vulir {
namespace {

std::string shellSingleQuote(const std::string &value) {
    std::string quoted = "'";
    for (char ch : value) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted += ch;
        }
    }
    quoted += "'";
    return quoted;
}

void writeLinesToFile(const std::vector<std::string> &lines, const std::filesystem::path &target_path) {
    const std::filesystem::path parent_dir = target_path.parent_path();
    if (!parent_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent_dir, ec);
        if (ec) {
            throw VulException("Failed to create directory: " + parent_dir.string() + ", reason: " + ec.message());
        }
    }
    std::ofstream file(target_path);
    if (!file.is_open()) {
        throw VulException("Failed to open file for writing: " + target_path.string());
    }
    for (const auto &line : lines) {
        file << line;
        if (line.empty() || line.back() != '\n') {
            file << "\n";
        }
    }
    file.close();
    if (!file) throw VulException("Failed to write " + target_path.string());
}

// Check the complete output tree, including scripts, runtime and project resources.
void checkProgramTargets(const std::filesystem::path &out, const string &program) {
    namespace fs = std::filesystem;
    const auto relative = fs::path(program).lexically_normal();
    auto conflict = [](const fs::path &path) {
        raiseDiagnostic(failure(ErrorCode::IR_IO, "Simulator target conflicts with output: " + path.string()));
    };
    auto part = relative.begin();
    if (*part == ".vulsim-build") {
        ++part;
        if (part == relative.end() || *part == "build" || *part == "release" || *part == "debug")
            conflict(relative);
    }
    fs::path parent;
    for (const auto &directory : relative.parent_path()) {
        parent /= directory;
        if (fs::exists(out / parent) && !fs::is_directory(out / parent)) conflict(parent);
    }
    for (const auto *suffix : {"", "_O3", "_debug"}) {
        const auto target = program + suffix;
        if (fs::exists(out / target)) conflict(target);
    }
}

// Keep compiler flags, component sources and dependency handling identical for
// direct builds and run.sh. Each mode owns its objects and link record.
void writeBuildScript(const std::filesystem::path &out, const string &mode,
                      const string &target, const string &flags, const string &sources) {
    const auto path = outputPath(out, mode + ".sh");
    std::ofstream script(path);
    script << R"SH(#!/bin/bash
# A sourced script may run in an if/|| context that disables errexit.
if [[ ${BASH_SOURCE[0]} != "$0" ]]; then
    if bash "${BASH_SOURCE[0]}"; then return 0; else return $?; fi
fi
set -euo pipefail
)SH"
           << "cache=.vulsim-build/" << mode << "\n"
           << "target=" << shellSingleQuote("./" + target) << "\n"
           << "flags=(" << driver::standard << " " << flags << " -I.)\n"
           << "sources=(" << sources << ")\n"
           << cxxCompilerScript
           << R"SH(cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
)SH";
    if (std::filesystem::path(target).lexically_normal().has_parent_path())
        script << "mkdir -p -- \"${target%/*}\"\n";
    script << R"SH(if ! command -v flock >/dev/null || [[ $(make --version 2>/dev/null) != "GNU Make "* ]]; then
    exec "$compiler" "${flags[@]}" "${sources[@]}" -o "$target"
fi
mkdir -p "$cache"
exec 9<"$cache"
flock 9

# Invalidate all objects if the command, source ordering or compiler changes.
stamp() { stat -Lc '%d %i %s %y %z' -- "$@"; }
signature=$(stamp "$compiler" && printf '%q ' "$compiler" "${flags[@]}" "${sources[@]}" \
    "${CPATH-}" "${CPLUS_INCLUDE_PATH-}" "${LIBRARY_PATH-}" "${COMPILER_PATH-}")
if [[ ${VULSIM_REBUILD:-0} == 1 || ! -s $cache/command ||
      "$signature" != "$(<"$cache/command")" ]]; then
    printf '%s\n' "$signature" > "$cache/command"
fi

# Let make read the compiler's escaped paths, including transitive headers.
# The dummy recipe gives make -q an action to report for stale objects.
objects=()
for i in "${!sources[@]}"; do
    obj="$cache/$i.o"
    dep="$cache/$i.d"
    objects+=("$obj")
    if [[ ! -s $dep || $cache/command -nt $obj ]] ||
       ! make -srRq -f "$dep" --eval="$obj: ; @:" "$obj"; then
        echo "Compiling ${sources[i]}"
        "$compiler" "${flags[@]}" -MD -MP -MF "$dep.tmp" -MT "$obj" \
            -c "${sources[i]}" -o "$obj.tmp"
        mv "$dep.tmp" "$dep"
        mv "$obj.tmp" "$obj"
    fi
done

# Re-link even if a different program replaced the executable more recently.
if [[ ! -x $target || ! -s $cache/link ||
      $(stamp "${objects[@]}" "$target") != "$(<"$cache/link")" ]]; then
    echo "Linking $target"
    "$compiler" "${flags[@]}" "${objects[@]}" -o "$cache/program"
    mv -f "$cache/program" "$target"
    stamp "${objects[@]}" "$target" > "$cache/link"
fi
)SH";
    script.close();
    if (!script) throw VulException("Failed to write " + path.string());
}

} // namespace

void emitSim(const VulEmissionProject &project, const std::filesystem::path &out_path,
             const EmitOptions &options) try {
    if (!project.top_module_instance || !project.sim_top)
        throw VulException("Simulation requires a top module and a test harness");
    if (!project.emission_inputs) throw VulException("Missing simulation emission inputs");
    outputPath(out_path, options.program); // Also constrain the executable created by build.sh.
    const ComponentDebugSources debug_sources(project, out_path);
    const bool uses_test_api = simgen::usesTestApi(project.test_harness);
    {
        VulErrorContextGuard _err("generating project header code");
        auto header = simgen::genStaticProjectHeaderCode(
            project.global_configlib, project.global_bundlelib, project.global_helper_codes);
        if (uses_test_api)
            simgen::appendTestApi(header, project.global_bundlelib);
        writeLinesToFile(header, outputPath(out_path, driver::projectHeader));
    }

    const auto &plan = project.emission_inputs->observation;

    // gen module
    std::map<std::string, simgen::StaticModuleCodeHpp> grouped_codes;
    std::map<std::string, std::string> grouped_impl_paths;
    std::unordered_set<std::string> copied_resources;
    for (const auto &definition : groupModuleDefinitions(project.top_module_instance)) {
        const auto &mod_instance = definition.instances.front();
        const std::string decl_path = emission::simDeclPath(*mod_instance);
        VulErrorContextGuard _err("generating code for module instance: " + emission::concreteClassName(*mod_instance));

        auto codes = simgen::genStaticModuleCodeHpp(definition, plan.table);
        debug_sources.remap(codes.decl_debug);
        debug_sources.remap(codes.impl_debug);
        auto &group = grouped_codes[decl_path];
        group.decl.insert(group.decl.end(), codes.decl.begin(), codes.decl.end());
        group.decl_debug.insert(group.decl_debug.end(), codes.decl_debug.begin(), codes.decl_debug.end());
        group.impl.insert(group.impl.end(), codes.impl.begin(), codes.impl.end());
        group.impl_debug.insert(group.impl_debug.end(), codes.impl_debug.begin(), codes.impl_debug.end());
        grouped_impl_paths[decl_path] = emission::simImplPath(*mod_instance);
        for (const auto &res_file : codes.resource_files) {
            if (copied_resources.insert(res_file).second)
                vulresource::write(*project.resources.at(res_file), out_path);
        }
    }

    for (auto &[path, codes] : grouped_codes) {
        const auto &impl_path = grouped_impl_paths.at(path);
        writeLinesToFile(codes.decl, outputPath(out_path, path));
        writeLinesToFile(codes.impl, outputPath(out_path, impl_path));
        vulDebugWriteMapToFile(vulDebugBuildGeneratedMap(codes.decl_debug), outputPath(out_path, path + ".dbgmap").string());
        vulDebugWriteMapToFile(vulDebugBuildGeneratedMap(codes.impl_debug), outputPath(out_path, impl_path + ".dbgmap").string());
    }

    // gen test harness module
    {
        VulErrorContextGuard _err("generating test harness code");

        auto testharness_code = simgen::genStaticTestHarnessCodeHpp(
            project.test_harness, *project.top_module_instance,
            plan.enabled, plan.breaks, plan.history, options.journal ? &project.global_bundlelib : nullptr
        );
        const auto harness_path = emission::simDeclPath(*project.sim_top);
        writeLinesToFile(testharness_code.codes, outputPath(out_path, harness_path));
        vulDebugWriteMapToFile(testharness_code.debug_lines, outputPath(out_path, harness_path + ".dbgmap").string());
    }

    // gen VulTestMain.hpp
    {
        VulErrorContextGuard _err("generating VulTestMain.hpp");

        vector<string> testmain_code = simgen::genStaticTestMainHpp(project.top_module_instance);
        writeLinesToFile(testmain_code, outputPath(out_path, driver::simMain));
    }

    // copy vullib runtime files to output directory
    {
        VulErrorContextGuard _err("copying runtime library files");

        copyVulLibFiles(options.library, out_path, VulLibFiles);
        if (options.journal) copyVulLibFiles(options.library, out_path, VulJournalHeaders);
        if (uses_test_api)
            copyVulLibFiles(options.library, out_path, VulTestHeaders);
    }

    if (!project.component_lock.empty())
        writeLinesToFile({project.component_lock}, outputPath(out_path, "components.lock.json"));
    string source_args = "main.cpp";
    for (const auto &unit : copyCompilationInputs(project, out_path))
        for (const auto &file : unit.sources)
            source_args += " " + shellSingleQuote(file);

    const auto &projname = options.program;
    // Release tests use the optimized model but keep TestMain assertions live.
    const string flags = string(options.release ? "" : "-g ") + driver::simOptimization(options.release);
    writeBuildScript(out_path, "build", projname, flags, source_args);
    writeBuildScript(out_path, "release", projname + "_O3", driver::simOptimization(true), source_args);
    // Generated adapters shadow fields, may ignore ports, and convert between
    // fixed widths. Keep these diagnostics as warnings.
    writeBuildScript(out_path, "debug", projname + "_debug",
        "-g -O1 -fsanitize=address,undefined,leak -fno-omit-frame-pointer "
        "-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion "
        "-Wshadow -Wnull-dereference -Wdouble-promotion -Wformat=2 "
        "-Wundef -Wuninitialized -Werror -Wno-error=shadow -Wno-error=unused-parameter "
        "-Wno-error=implicit-int-conversion -Wno-error=shorten-64-to-32 "
        "-Wno-error=sign-conversion", source_args);

    const auto run_path = outputPath(out_path, "run.sh");
    std::ofstream run_script(run_path);
    if (!run_script.is_open()) {
        throw VulException("Failed to create run script.");
    }
    run_script << "#!/usr/bin/env bash\n"
                  "__vulsimgen_run_main() (\n"
                  "set -euo pipefail\n"
                  "SCRIPT_DIR=\"$(cd \"$(dirname \"${BASH_SOURCE[0]}\")\" && pwd)\"\n"
                  "bash \"$SCRIPT_DIR/build.sh\" || return $?\n"
                  "cd \"$SCRIPT_DIR\" || return $?\n"
               << "exec " << shellSingleQuote("./" + projname) << " \"$@\"\n"
                  ")\n"
                  "__vulsimgen_run_dispatch() {\n"
                  "  local status\n"
                  "  if __vulsimgen_run_main \"$@\"; then status=0; else status=$?; fi\n"
                  "  unset -f __vulsimgen_run_main __vulsimgen_run_dispatch\n"
                  "  return \"$status\"\n"
                  "}\n"
                  "if [[ \"${BASH_SOURCE[0]}\" != \"$0\" ]]; then\n"
                  "  if __vulsimgen_run_dispatch \"$@\"; then return 0; else return $?; fi\n"
                  "fi\n"
                  "__vulsimgen_run_dispatch \"$@\"\n"
                  "exit $?\n";
    run_script.close();
    if (!run_script) {
        throw VulException("Failed to write run script.");
    }
    checkProgramTargets(out_path, projname);
    std::filesystem::permissions(
        run_path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
            std::filesystem::perms::owner_exec | std::filesystem::perms::group_read |
            std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
            std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace);
} catch (const std::filesystem::filesystem_error &e) {
    raiseDiagnostic(failure(ErrorCode::IR_IO, e.what()));
}

} // namespace vulir
