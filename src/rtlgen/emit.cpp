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

#include "vulir/emission_inputs.hpp"

#include "component_debug.hpp"
#include "cxx_compiler.hpp"
#include "debugmap.hpp"
#include "module/definition.hpp"
#include "instance_graph.h"
#include "module/instance.hpp"
#include "emission_project.hpp"
#include "resource_utils.hpp"
#include "rtlgen.h"
#include "emission/headers.hpp"
#include "vullib.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

class TaskDashboard {
public:
    TaskDashboard(unsigned worker_count, unsigned total)
        : total_(total), workers_(worker_count) {
#ifndef _WIN32
        interactive_ = isatty(STDOUT_FILENO) != 0;
#endif
        if (interactive_) render();
        else printProgress();
    }

    void start(unsigned worker, const std::string &module, const std::string &stage) {
        workers_[worker] = {module, stage, true};
        refresh();
    }
    void update(unsigned worker, const std::string &stage) {
        if (worker < workers_.size() && workers_[worker].active) workers_[worker].stage = stage;
        refresh();
    }
    void complete(unsigned worker, bool failed) {
        ++completed_;
        if (failed) ++failed_;
        if (worker < workers_.size()) workers_[worker] = {{}, failed ? "failed" : "completed", false};
        refresh();
    }
    unsigned failed() const { return failed_; }

private:
    struct Worker { std::string module; std::string stage; bool active = false; };
    bool interactive_ = false;
    unsigned total_;
    unsigned completed_ = 0;
    unsigned failed_ = 0;
    std::vector<Worker> workers_;

    std::string progress() const {
        return "[vulrtlgen] Tasks: " + std::to_string(completed_) + "/" + std::to_string(total_) +
               " completed, " + std::to_string(failed_) + " failed";
    }
    std::string workerLine(unsigned index) const {
        const Worker &worker = workers_[index];
        if (!worker.active) return "Worker " + std::to_string(index + 1) + ": idle";
        return "Worker " + std::to_string(index + 1) + ": module " + worker.module + " : + " + worker.stage;
    }
    void render() const {
        const unsigned rows = static_cast<unsigned>(workers_.size()) + 1;
        if (rendered_) std::cout << "\033[" << rows << "A";
        std::cout << "\r\033[2K" << progress() << '\n';
        for (unsigned index = 0; index < workers_.size(); ++index)
            std::cout << "\r\033[2K" << workerLine(index) << '\n';
        std::cout.flush();
        rendered_ = true;
    }
    void printProgress() const {
        std::cout << progress() << std::endl;
        for (unsigned index = 0; index < workers_.size(); ++index)
            if (workers_[index].active) std::cout << workerLine(index) << std::endl;
    }
    void refresh() const { if (interactive_) render(); else printProgress(); }
    mutable bool rendered_ = false;
};

class TaskReporter {
public:
    explicit TaskReporter(int fd = -1, std::string *direct_errors = nullptr)
        : fd_(fd), direct_errors_(direct_errors) {}
    void progress(const std::string &message) const { send('P', message); }
    void error(const std::string &message) const {
        if (fd_ < 0 && direct_errors_) *direct_errors_ += message;
        else if (fd_ < 0) std::cerr << message << std::flush;
        else send('E', message);
    }
private:
    int fd_;
    std::string *direct_errors_;
    void send(char kind, const std::string &message) const {
#ifdef _WIN32
        (void)kind;
        (void)message;
        return;
#else
        if (fd_ < 0) return;
        const std::uint32_t size = static_cast<std::uint32_t>(message.size());
        char header[5] = {kind, 0, 0, 0, 0};
        std::memcpy(header + 1, &size, sizeof(size));
        auto write_all = [&](const char *data, std::size_t remaining) {
            while (remaining) {
                const ssize_t written = write(fd_, data, remaining);
                if (written <= 0) return;
                data += written;
                remaining -= static_cast<std::size_t>(written);
            }
        };
        write_all(header, sizeof(header));
        write_all(message.data(), message.size());
#endif
    }
};

// Fork only from the single-threaded coordinator; workers own all RTLzz state.
class ModuleTasks {
public:
    struct Failure { std::string module; std::string output; };
    ModuleTasks(unsigned limit, unsigned total)
        : limit_(limit), dashboard_(limit > 1 ? std::make_unique<TaskDashboard>(limit, total) : nullptr) {
#ifdef _WIN32
        if (limit > 1) throw VulException("Parallel module processes require a POSIX platform");
#endif
    }
    ~ModuleTasks() {
#ifndef _WIN32
        for (auto &child : children_) {
            if (child.read_fd >= 0) close(child.read_fd);
            int status = 0;
            while (waitpid(child.pid, &status, 0) < 0 && errno == EINTR) {}
        }
#endif
    }

    template<class Function> void launch(const std::string &module, Function function) {
        if (limit_ == 1) {
            std::string errors;
            TaskReporter reporter(-1, &errors);
            const int status = function(reporter);
            if (status != 0) failures_.push_back({module, errors.empty() ? "Module task returned failure.\n" : std::move(errors)});
            return;
        }
#ifndef _WIN32
        while (children_.size() >= limit_) waitForEvent();
        int pipes[2];
        if (pipe(pipes) != 0) throw VulException("Failed to create module task progress pipe");
        std::cout.flush();
        std::cerr.flush();
        const pid_t pid = fork();
        if (pid < 0) {
            close(pipes[0]); close(pipes[1]);
            throw VulException("Failed to start module task");
        }
        const unsigned worker = next_worker_++ % limit_;
        if (pid == 0) {
            close(pipes[0]);
            int status = 1;
            TaskReporter reporter(pipes[1]);
            try { status = function(reporter); }
            catch (const std::exception& error) { reporter.error(std::string("ERROR: ") + error.what() + "\n"); }
            catch (...) { reporter.error("ERROR: Unknown module task failure\n"); }
            close(pipes[1]);
            _exit(status);
        }
        close(pipes[1]);
        const int flags = fcntl(pipes[0], F_GETFL, 0);
        if (flags >= 0) fcntl(pipes[0], F_SETFL, flags | O_NONBLOCK);
        children_.push_back({pid, pipes[0], worker, module});
        dashboard_->start(worker, module, "starting");
#endif
    }

    bool finish() {
#ifndef _WIN32
        while (!children_.empty()) waitForEvent();
#endif
        return failures_.empty();
    }
    const std::vector<Failure> &failures() const { return failures_; }

private:
    unsigned limit_;
    std::unique_ptr<TaskDashboard> dashboard_;
    std::vector<Failure> failures_;
#ifndef _WIN32
    struct Child {
        pid_t pid;
        int read_fd;
        unsigned worker;
        std::string module;
        std::vector<char> received;
        std::string errors;
    };
    std::vector<Child> children_;
    unsigned next_worker_ = 0;

    void consume(Child &child) {
        char buffer[4096];
        for (;;) {
            const ssize_t count = read(child.read_fd, buffer, sizeof(buffer));
            if (count > 0) child.received.insert(child.received.end(), buffer, buffer + count);
            else if (count == 0) { close(child.read_fd); child.read_fd = -1; break; }
            else if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            else if (errno == EINTR) continue;
            else { close(child.read_fd); child.read_fd = -1; break; }
        }
        std::size_t offset = 0;
        while (child.received.size() - offset >= 5) {
            std::uint32_t size = 0;
            std::memcpy(&size, child.received.data() + offset + 1, sizeof(size));
            if (size > 16 * 1024 * 1024) throw VulException("Invalid module task progress record");
            if (child.received.size() - offset < 5 + size) break;
            const std::string message(child.received.data() + offset + 5, size);
            if (child.received[offset] == 'P') dashboard_->update(child.worker, message);
            else if (child.received[offset] == 'E') child.errors += message;
            offset += 5 + size;
        }
        if (offset) child.received.erase(child.received.begin(), child.received.begin() + offset);
    }
    void consumeAll() { for (auto &child : children_) if (child.read_fd >= 0) consume(child); }
    void reapFinished() {
        // In-process callers may own other children. Only collect our workers.
        for (auto found = children_.begin(); found != children_.end();) {
            int status = 0;
            pid_t pid;
            do { pid = waitpid(found->pid, &status, WNOHANG); } while (pid < 0 && errno == EINTR);
            if (pid < 0) throw VulException("Failed to wait for module task");
            if (pid == 0) {
                ++found;
                continue;
            }
            while (found->read_fd >= 0) consume(*found);
            const bool failed = !WIFEXITED(status) || WEXITSTATUS(status) != 0;
            if (failed) {
                if (WIFSIGNALED(status)) found->errors += "Terminated by signal " + std::to_string(WTERMSIG(status)) + "\n";
                if (found->errors.empty()) found->errors = "Module task returned failure without diagnostic output.\n";
                failures_.push_back({found->module, std::move(found->errors)});
            }
            dashboard_->complete(found->worker, failed);
            found = children_.erase(found);
        }
    }
    void waitForEvent() {
        consumeAll();
        reapFinished();
        if (children_.empty()) return;
        std::vector<pollfd> poll_fds;
        for (const auto &child : children_) if (child.read_fd >= 0) poll_fds.push_back({child.read_fd, POLLIN | POLLHUP, 0});
        if (!poll_fds.empty()) {
            int result;
            do { result = poll(poll_fds.data(), poll_fds.size(), 100); } while (result < 0 && errno == EINTR);
            if (result < 0) throw VulException("Failed to read module task progress");
        }
        consumeAll();
        reapFinished();
    }
#endif
};

void writeLinesToFile(const std::vector<std::string> &lines, const std::string &filepath) {
    const std::filesystem::path target_path(filepath);
    const std::filesystem::path parent_dir = target_path.parent_path();
    if (!parent_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent_dir, ec);
        if (ec) {
            throw VulException("Failed to create directory: " + parent_dir.string() + ", reason: " + ec.message());
        }
    }
    std::ofstream file(filepath);
    if (!file.is_open()) {
        throw VulException("Failed to open file for writing: " + filepath);
    }
    for (const auto &line : lines) {
        file << line;
        if (line.empty() || line.back() != '\n') {
            file << "\n";
        }
    }
    file.close();
    if (!file) throw VulException("Failed to write file: " + filepath);
}

std::string joinNames(const std::vector<std::string> &names) {
    if (names.empty()) {
        return "<not provided by RTLzz>";
    }
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += names[i];
    }
    return out;
}

int emitModule(rtlgen::RTLGenResult &codes, const VulStaticModuleInstance &module,
               const std::filesystem::path &out_path, const vulir::EmitOptions &options,
               const PipelineTimingConfig &timing, TaskReporter &reporter) {
    const bool release = options.release;
    const auto hls_out_path = vulir::outputPath(out_path, module.rtlConcreteHlsPath());
    const auto sv_out_path = vulir::outputPath(out_path, module.rtlConcreteSvPath());
    // RTLzz needs a source file. Remove it on every exit in release mode.
    struct IntermediateCleanup {
        std::filesystem::path path;
        bool enabled;
        ~IntermediateCleanup() {
            if (enabled) { std::error_code ec; std::filesystem::remove(path, ec); }
        }
    } cleanup{hls_out_path, release};
    IntermediateCleanup config_cleanup{hls_out_path.string() + ".config.hpp",
                                       release && !codes.config_header.empty()};
    if (!codes.config_header.empty()) writeLinesToFile(codes.config_header, config_cleanup.path.string());
    writeLinesToFile(codes.logic_hls_codes, hls_out_path.string());
    if (!release) vulDebugWriteMapToFile(codes.logic_hls_debug_lines, hls_out_path.string() + ".dbgmap");
    rtlgen::LogicRTLResult rtlzz_result =
        rtlgen::appendLogicRTL(codes, module, hls_out_path.string(), options.library,
                              1024, release, options.circt,
                              options.processes > 1 || options.events != &std::cout
                                  ? std::function<void(const std::string &)>([&reporter](const std::string &step) { reporter.progress(step); })
                                  : std::function<void(const std::string &)>{}, &timing);
    if (!rtlzz_result.ok) {
        std::filesystem::path error_dbg_path;
        if (!release) {
            error_dbg_path = sv_out_path.parent_path() / "error.dbg";
            if (rtlzz_result.error_debug_codelines.empty()) {
                rtlzz_result.error_debug_codelines.push_back(
                    "RTLzz did not provide an error debug snapshot for this failure.\n"
                );
            }
            writeLinesToFile(rtlzz_result.error_debug_codelines, error_dbg_path.string());
        }
        std::string failure;
        if (!release) {
            failure += "RTLzz error signal(s): " + joinNames(rtlzz_result.error_signal_names) + "\n";
            failure += "RTLzz error debug file: " + error_dbg_path.string() + "\n";
            if (!rtlzz_result.error_signal_debug_text.empty()) {
                failure += "RTLzz error signal debug:\n" + rtlzz_result.error_signal_debug_text;
                if (failure.back() != '\n') failure += '\n';
            } else {
                failure += "RTLzz error signal debug: <not provided by RTLzz>\n";
            }
        }
        failure += "Error: " + rtlzz_result.error + "\n";
        reporter.error(failure);
        return 1;
    }
    std::vector<std::string> rtlzz_debug_codelines =
        std::move(rtlzz_result.debug_codelines);
    writeLinesToFile(codes.rtl_skeleten_codes, sv_out_path.string());
    if (!release) vulDebugWriteMapToFile(codes.rtl_skeleten_debug_lines, sv_out_path.string() + ".dbgmap");
    if (!release) {
        const auto path = sv_out_path.string() + ".signals";
        std::ofstream index(path);
        index << "VUL-SIGNALS 1 " << module.rtlConcreteClassName() << '\n';
        for (const auto &[name, trace] : codes.signal_traces) {
            index << name << ' ' << trace.rtl_line << ' ' << trace.relation;
            for (const auto &loc : trace.locations)
                index << ' ' << std::quoted(loc.file) << ' ' << loc.line << ' ' << loc.column;
            index << '\n';
        }
        index.close();
        if (!index) throw VulException("Failed to write signal index " + path);
    }
    if (!release && !rtlzz_debug_codelines.empty()) {
        writeLinesToFile(rtlzz_debug_codelines, sv_out_path.string() + ".dbg");
    }
    return 0;
}

void writeVerilatorScript(const std::filesystem::path &script_path, const std::string &top_module_name, bool driver_files) {
    std::ofstream script(script_path);
    if (!script.is_open()) {
        throw VulException("Failed to create Verilator run script.");
    }
    script << "#!/usr/bin/env bash\n"
              "__vulrtlgen_run_main() (\n"
              "set -euo pipefail\n"
              "if [[ \"${VULCOMP_DRIVER_MODE:-}\" != run ]]; then\n"
           << vulir::cxxCompilerScript
           << "fi\n"
              "SCRIPT_DIR=\"$(cd \"$(dirname \"${BASH_SOURCE[0]}\")\" && pwd)\"\n"
              "cd \"$SCRIPT_DIR\"\n"
              "COMPONENT_ARGS=()\n"
              "EXCLUDE_COMPONENTS=()\n"
              "if [[ -f components.f ]]; then\n"
              "  COMPONENT_ARGS=(-f components.f)\n"
              "  EXCLUDE_COMPONENTS=(-not -path './components/*')\n"
              "fi\n"
              "mapfile -d '' RTL_FILES < <(find . -type f -name '*.sv' -not -path './obj_dir/*' \"${EXCLUDE_COMPONENTS[@]}\" -print0 | sort -z)\n"
              "shopt -s nullglob\n"
              "DRIVER_SOURCES=(./*.cpp)\n"
              "shopt -u nullglob\n"
              "if (( ${#RTL_FILES[@]} == 0 )); then\n"
              "  echo 'No SystemVerilog files found in the output directory.' >&2\n"
              "  exit 1\n"
              "fi\n"
              "if (( ${#DRIVER_SOURCES[@]} != 1 )); then\n"
              "  echo \"Expected exactly one top-level C++ test driver, found ${#DRIVER_SOURCES[@]}.\" >&2\n"
              "  printf '  %s\\n' \"${DRIVER_SOURCES[@]}\" >&2\n"
              "  exit 1\n"
              "fi\n"
              "BUILD_LOG=\"$SCRIPT_DIR/verilator_build.log\"\n"
              "RUN_LOG=\"$SCRIPT_DIR/simulation.log\"\n"
              "DRIVER_SOURCE=\"${DRIVER_SOURCES[0]}\"\n"
              "if [[ \"${VULCOMP_DRIVER_MODE:-}\" != run ]]; then\n"
              "echo \"Building Verilator simulation; log: $BUILD_LOG\"\n"
           << R"sh(# verilated.mk sets CXX and LINK. Keep the path out of make syntax:
# MAKEFLAGS parsing and recipe expansion each remove one level of $ quoting.
flags='CXX="$$$$VUL_CXX" LINK="$$$$VUL_CXX" CFG_CXXFLAGS_COROUTINES=-std=c++20'
stamp=obj_dir/.vul-cxx
signature=$(stat -Lc '%d %i %s %y %z' -- "$compiler" && printf '%q' "$compiler") || exit 1
make_flags=${GNUMAKEFLAGS:-}
if [[ -d obj_dir && ( ! -f $stamp || $(<"$stamp") != "$signature" ) ]]; then
  # A failed compiler switch must not leave the previous stamp valid.
  : > "$stamp" || exit 1
  # A changing Verilator command line would trigger another rebuild next run.
  make_flags+=" -B"
fi
if VUL_CXX="$compiler" GNUMAKEFLAGS="$make_flags" MAKEFLAGS="${MAKEFLAGS:-} $flags" \
   verilator --cc --exe --build --top-module )sh" << top_module_name
           << " --Mdir obj_dir -CFLAGS '-std=c++20" << (driver_files ? " -I.." : "") << "' \"${COMPONENT_ARGS[@]}\" \"${RTL_FILES[@]}\" \"$DRIVER_SOURCE\" >\"$BUILD_LOG\" 2>&1; then\n"
              "  printf '%s\\n' \"$signature\" > \"$stamp\" || exit 1\n"
              "else\n"
              "  status=$?\n"
              "  echo \"Verilator build failed (exit $status); log: $BUILD_LOG\" >&2\n"
              "  cat \"$BUILD_LOG\" >&2\n"
              "  exit \"$status\"\n"
              "fi\n"
              "fi\n"
              "if [[ \"${VULCOMP_DRIVER_MODE:-}\" == build ]]; then exit 0; fi\n"
              "echo \"Running simulation; log: $RUN_LOG\"\n"
              "if \"$SCRIPT_DIR/obj_dir/V" << top_module_name
           << "\" \"$@\" >\"$RUN_LOG\" 2>&1; then\n"
              "  status=0\n"
              "else\n"
              "  status=$?\n"
              "fi\n"
              "cat \"$RUN_LOG\"\n"
              "if (( status != 0 )); then\n"
              "  echo \"Simulation failed (exit $status); log: $RUN_LOG\" >&2\n"
              "fi\n"
              "exit \"$status\"\n"
              ")\n"
              "__vulrtlgen_run_dispatch() {\n"
              "  local status\n"
              "  if __vulrtlgen_run_main \"$@\"; then status=0; else status=$?; fi\n"
              "  unset -f __vulrtlgen_run_main __vulrtlgen_run_dispatch\n"
              "  return \"$status\"\n"
              "}\n"
              "if [[ \"${BASH_SOURCE[0]}\" != \"$0\" ]]; then\n"
              "  if __vulrtlgen_run_dispatch \"$@\"; then return 0; else return $?; fi\n"
              "fi\n"
              "__vulrtlgen_run_dispatch \"$@\"\n"
              "exit $?\n";
    script.close();
    if (!script) {
        throw VulException("Failed to write Verilator run script.");
    }
    std::filesystem::permissions(
        script_path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
            std::filesystem::perms::owner_exec | std::filesystem::perms::group_read |
            std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
            std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace);
}

} // namespace

namespace vulir {

void validateRtlDriver(const VulConcreteProject &project, const EmitOptions &options) {
    if (!project.top_module_instance)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "RTL generation requires a top module", "/entry/top"));
    if (options.test_driver && !project.sim_top)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "Verilator driver requires a test harness", "/entry/harness"));
    if (options.journal && !options.test_driver)
        throw VulException("E_ARG: Journaling requires a TestMain driver");
    if (!options.processes) throw VulException("E_ARG: RTL process count must be positive");
    if (options.release && options.test_driver) {
        for (const auto &[name, query] : project.test_harness.queries) {
            auto port = project.top_module_instance->queries.find(name);
            if (port != project.top_module_instance->queries.end() && port->second.debug)
                throw VulException("E_INTERFACE: release RTL omits debug query " + name + " used by TestMain");
        }
    }
}

void emitRtl(const VulEmissionProject &project, const std::filesystem::path &out_path,
             const EmitOptions &options, const PipelineTimingConfig &timing) try {
    validateRtlDriver(project, options);
    if (!project.emission_inputs) throw VulException("Missing RTL emission inputs");
    auto *events = options.events;
    const bool release = options.release;
    const bool test_driver = options.test_driver;

    // Determine the unique generated modules before launching workers so the
    // dashboard can display a stable total task count.
    std::unordered_set<std::string> copied_resources;
    std::vector<shared_ptr<VulStaticModuleInstance>> modules;
    const auto definitions = groupModuleDefinitions(project.top_module_instance);
    for (const auto &definition : definitions) {
        const auto &mod_instance = definition.instances.front();
        if (!mod_instance->definition->external()) modules.push_back(mod_instance);
    }

    const ComponentDebugSources debug_sources(project, out_path);
    if (!project.component_lock.empty() && !release)
        writeLinesToFile({project.component_lock}, (out_path / "components.lock.json").string());
    {
        VulErrorContextGuard guard("writing component RTL file list");
        vector<string> file_list;
        for (const auto &unit : copyCompilationInputs(project, out_path)) {
            for (const auto &dir : unit.include_dirs) file_list.push_back("+incdir+" + dir);
            for (const auto &file : unit.sources) file_list.push_back("\"" + file + "\"");
        }
        if (release && events && !file_list.empty()) {
            *events << "[vulrtlgen] Component compilation order and include paths relative to the output directory:\n";
            for (const auto &line : file_list) *events << line << '\n';
        }
        if ((!release || test_driver) && !file_list.empty()) {
            writeLinesToFile(file_list, (out_path / "components.f").string());
        }
    }

    ModuleTasks tasks(options.processes, static_cast<unsigned>(modules.size()));
    for (const auto &mod_instance : modules) {
        VulErrorContextGuard _err("generating code for module instance: " + mod_instance->rtlConcreteClassName());

        if (options.processes == 1 && events) {
            *events << "[vulrtlgen] module " << mod_instance->rtlConcreteClassName()
                      << ": generating RTL skeleton and API-inline logic\n";
        }
        auto codes = rtlgen::genModuleRTL(
            *mod_instance,
            project.global_configlib,
            project.global_bundlelib,
            project.global_helper_codes,
            release,
            project.global_helper_debug
        );
        if (!project.component_debug_sources.empty()) {
            debug_sources.remap(codes.logic_hls_debug);
            debug_sources.remap(codes.logic_hls_debug_lines);
            debug_sources.remap(codes.rtl_skeleten_debug);
            debug_sources.remap(codes.rtl_skeleten_debug_lines);
            for (auto &unit : codes.pipelines) {
                debug_sources.remap(unit.declaration_loc);
                debug_sources.remap(unit.debug);
            }
            for (auto &[_, trace] : codes.signal_traces) debug_sources.remap(trace.locations);
        }
        // Shared resources are copied only by the coordinator, once per path.
        for (const auto &resource : codes.resource_files) {
            if (!copied_resources.insert(resource).second) continue;
            vulresource::write(*project.resources.at(resource), out_path);
        }
        tasks.launch(mod_instance->rtlConcreteClassName(), [&](TaskReporter &reporter) {
            return emitModule(codes, *mod_instance, out_path, options, timing, reporter);
        });
    }
    if (!tasks.finish()) {
        std::string summary = "[vulrtlgen] Summary: " + std::to_string(tasks.failures().size()) + " module task(s) failed";
        for (const auto &failure : tasks.failures()) {
            summary += "\n[vulrtlgen] Failed module " + failure.module + ":\n" + failure.output;
            if (summary.back() == '\n') summary.pop_back();
        }
        throw VulException(summary);
    }

    if (release && !project.component_lock.empty()) {
        // Keep release trees consumable by HDL-only file collectors.
        std::ofstream rtl(outputPath(out_path, project.top_module_instance->rtlSvPath()), std::ios::app);
        rtl << "\n// VULCOMP_LOCK " << project.component_lock << "\n";
        rtl.close();
        if (!rtl) throw VulException("Cannot append component resolution to release RTL");
    }
    if (events) *events << "[vulrtlgen] Summary:\n";

    if (test_driver) {
        VulErrorContextGuard _err("generating Verilator TestMain cpp");
        VulDebugLines driver_map;
        auto testmain_code = rtlgen::genVerilatorTestMainCpp(project, "", &driver_map, options.journal);
        if (!release) vulDebugWriteMapToFile(driver_map, (out_path / "VulTestMain.cpp.dbgmap").string());
        writeLinesToFile(testmain_code, (out_path / "VulTestMain.cpp").string());
    }

    // copy vullib files to output directory
    {
        VulErrorContextGuard _err("copying vul library files");
        if (events) *events << "[vulrtlgen] copying vul library files from " << options.library << " to " << out_path.string() << std::endl;

        copyVulLibFiles(options.library, out_path, VulRTLLibFiles);
        if (!release || test_driver) {
            copyVulLibFiles(options.library, out_path, VulRTLDriverHeaders);
            if (options.journal) copyVulLibFiles(options.library, out_path, VulJournalHeaders);
            if (simgen::usesTestApi(project.test_harness))
                copyVulLibFiles(options.library, out_path, VulTestHeaders);
        }
    }

    if (test_driver) {
        VulErrorContextGuard _err("generating Verilator run script");
        writeVerilatorScript(out_path / "run.sh", project.top_module_instance->simClassName(),
                             project.emission_inputs->driver_files);
    }

    const std::filesystem::path absolute_out_path =
        std::filesystem::absolute(out_path).lexically_normal();
    const std::filesystem::path top_rtl_path =
        outputPath(absolute_out_path, project.top_module_instance->rtlSvPath());
    if (events) *events << "[vulrtlgen] generation complete: output=\""
              << absolute_out_path.string() << "\"; top file=\""
              << top_rtl_path.string() << "\"; top module="
              << project.top_module_instance->simClassName() << std::endl;
} catch (const std::filesystem::filesystem_error &error) {
    raiseDiagnostic(failure(ErrorCode::IR_IO, error.what()));
}

} // namespace vulir
