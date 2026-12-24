#include "vulir/project.hpp"

#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using namespace vulir;
namespace fs = std::filesystem;

void check(bool condition, const string &message) {
    if (!condition) throw std::runtime_error("VULIR generation: " + message);
}

OperationResult executeChecked(Project &project, const VulOperation &command) {
    auto result = project.execute(command);
    check(result.ok(), result.status.message);
    return result;
}

void addCounter(Project &project, const string &name, const string &width) {
    executeChecked(project, AddUnit{Unit{"module", name, name}});
    executeChecked(project, AddNode{name, {"parameter", name + ".width", {{"name", "WIDTH"}, {"default", width}}}});
    Node reg{"register", name + ".reg", {{"name", "value"}, {"type", "Int<WIDTH>"}}};
    reg.reset = Code{"value = 254u;"};
    executeChecked(project, AddNode{name, reg});
    Node tick{"tick", name + ".tick"};
    tick.body = Code{"value.setnext(value.get() + 1);"};
    executeChecked(project, AddNode{name, tick});
    Node query{"query", name + ".read", {{"name", "readValue"}, {"type", "Int<WIDTH>"}}};
    query.body = Code{"return value.get();"};
    executeChecked(project, AddNode{name, query});
}

void addHarness(Project &project) {
    Unit harness{"harness", "bench"};
    harness.includes = {"cstdio"};
    harness.decls = {{"query", "bench.read", {{"name", "readValue"}, {"type", "Int<8>"}}},
                     {"simulation", "bench.run"}};
    harness.decls.back().body = Code{R"(
sim_reset();
unsigned samples[4];
for (auto &sample : samples) {
    sample = readValue().to<unsigned>();
    sim_nextcycle();
}
std::printf("VULIR counter %u %u %u %u\n", samples[0], samples[1], samples[2], samples[3]);
)"};
    executeChecked(project, AddUnit{harness});
}

void contains(const GeneratedFiles &result, const string &path, const string &text) {
    check(result.ok(), result.status.message);
    const auto file = result.files.find(path);
    check(file != result.files.end(), "missing " + path);
    check(file->second.find(text) != string::npos, path + " did not contain " + text);
}

void rejectEntry(const GeneratedFiles &result) {
    check(!result.ok() && result.status.code == ErrorCode::IR_ENTRY && !result.status.message.empty(),
          "expected an entry diagnostic, got " + result.status.message);
    check(result.files.empty() && result.executables.empty(), "rejected entry returned files");
}

// Rebuild each tree from the public return value alone, including permissions.
void materialize(const GeneratedFiles &result, const fs::path &root) {
    contains(result, "run.sh", "#!/usr/bin/env bash");
    check(result.executables.contains("run.sh"), "run.sh must be executable");
    for (const auto &name : result.executables)
        check(result.files.contains(name), "unknown executable " + name);
    for (const auto &[name, bytes] : result.files) {
        const fs::path relative(name);
        check(relative.is_relative() && relative.has_filename() && relative.lexically_normal() == relative,
              "expected a normalized relative path, got " + name);
        for (const auto &part : relative)
            check(part != ".." && part != ".", "invalid path component in " + name);
        const auto path = root / relative;
        fs::create_directories(path.parent_path());
        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(path, std::ios::binary);
        file.write(bytes.data(), bytes.size());
        file.close();
        if (result.executables.contains(name))
            fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
    }
}
} // namespace

void testVulirGeneration(const std::filesystem::path &work) {
    using enum ProjectState;
    Project project, other;
    addCounter(project, "Counter", "8");
    addHarness(project);
    executeChecked(project, SelectTop{"Counter", "bench"});
    // Reuse the same names and IDs in an independent project.
    addCounter(other, "Counter", "10");
    addCounter(other, "Alternate", "11");
    executeChecked(other, SelectTop{"Counter"});

    const auto sim = project.simgen();
    check(sim.ok() && sim.state == Buildable && sim.entry->harness == "bench" &&
          sim.target->backend == "sim", "simulation target");
    contains(sim, "sim/top.impl.hpp", "readValue");
    contains(sim, "sim.decl.hpp", "VULIR counter");
    contains(sim, "run.sh", "bash ./build.sh");
    contains(sim, "build.sh", "main.cpp");
    check(!sim.executables.contains("main.cpp"), "marked simulator source as executable");
    // The replay runs in a fresh directory containing only the returned files.
    BuildOptions nested;
    nested.program = "simulator's bin/models/Counter";
    const auto replay = project.simgen(nested);
    for (const auto *script : {"build.sh", "release.sh", "debug.sh"}) {
        contains(replay, script, "mkdir -p --");
        check(sim.files.at(script).find("mkdir -p --") == string::npos, "unexpected target directory");
    }
    const auto rtl = project.rtlgen();
    check(rtl.ok() && rtl.state == Buildable && rtl.target->backend == "rtl" &&
          rtl.target->route == "native", "RTL target");
    contains(rtl, "sim/top.sv", "[7:0] readValue__query__");
    contains(rtl, "VulTestMain.cpp", "VULIR counter");
    contains(rtl, "run.sh", "--top-module Counter_sim_top");
    check(!rtl.executables.contains("sim/top.sv"), "marked hardware source as executable");

    BuildOptions options;
    options.entry = Entry{"Counter"};
    options.backend = VulComponentBackend::Simulation;
    const auto noHarness = project.assess(Buildable, options);
    check(!noHarness.ok() && noHarness.state == Editable && noHarness.status.code == ErrorCode::IR_ENTRY &&
          noHarness.target->backend == "sim", "simulation reused hardware-only context");
    options.backend = VulComponentBackend::RTL;
    options.config_dir = work / "missing-config";
    check(project.assess(Valid, options).state == Valid, "semantic check required generator configuration");
    const auto badConfig = project.assess(Buildable, options);
    check(!badConfig.ok() && badConfig.state == Valid && badConfig.status.phase == Phase::Generation &&
          !badConfig.entry->harness, "backend configuration failure lost semantic result");
    options.test_driver = true;
    const auto missingDriver = project.rtlgen(options);
    rejectEntry(missingDriver);
    check(missingDriver.state == Valid && missingDriver.status.phase == Phase::Generation &&
          missingDriver.status.path == "/entry/harness", "missing config masked invalid driver entry");
    options.test_driver = false;
    options.config_dir = "config";
    const auto restored = project.assess(Buildable, options);
    check(restored.ok() && restored.state == Buildable && restored.target->backend == "rtl",
          "did not reevaluate changed configuration");
    const auto bare = project.rtlgen(options);
    contains(bare, "top.sv", "[7:0] readValue__query__");
    check(!bare.files.contains("run.sh") && !bare.files.contains("VulTestMain.cpp") &&
          !bare.files.contains("sim/top.sv") && bare.executables.empty(), "driver returned for hardware-only entry");
    rejectEntry(project.simgen(options));
    rejectEntry(other.simgen());
    options.test_driver = true;
    rejectEntry(project.rtlgen(options));
    options.test_driver = false;
    for (const auto *name : {"../escape", "main.cpp", "./run.sh", "sim", "sim/top.impl.hpp",
                             "build.sh/Main", ".vulsim-build", ".vulsim-build/build/program"}) {
        BuildOptions invalid;
        invalid.program = name;
        const auto unsafe = project.simgen(invalid);
        check(unsafe.status.code == ErrorCode::IR_IO && unsafe.state == Valid &&
              unsafe.files.empty() && unsafe.executables.empty(), "invalid simulator program " + invalid.program);
    }
    options.entry = Entry{"Missing"};
    rejectEntry(project.rtlgen(options));
    options.entry = Entry{"Counter", "missing-bench"};
    rejectEntry(project.simgen(options));
    check(project.document().entry->harness == "bench", "call-level entry changed the stored harness");

    options.entry = Entry{"Alternate"};
    const auto alternate = other.rtlgen(options);
    contains(alternate, "top.sv", "module Alternate_top(");
    contains(alternate, "top.sv", "[10:0] readValue__query__");
    contains(other.rtlgen(), "top.sv", "[9:0] readValue__query__");
    auto width = executeChecked(other, GetNode{"Counter.width"}).get<Node>();
    width.attrs["default"] = "13";
    executeChecked(other, UpdateNode{width});
    contains(other.rtlgen(), "top.sv", "[12:0] readValue__query__");

    // A backend failure can occur after intermediate files have been written.
    auto tick = executeChecked(other, GetNode{"Counter.tick"}).get<Node>();
    tick.body = Code{"value.setnext(undefined_value);"};
    executeChecked(other, UpdateNode{tick});
    const auto failed = other.rtlgen();
    check(!failed.ok() && failed.state == Valid && failed.status.code == ErrorCode::IR_GENERATION &&
          failed.status.message.find("Counter_top") != string::npos &&
          failed.status.message.find("undefined_value") != string::npos,
          "missing failed module diagnostic: " + failed.status.message);
    check(failed.files.empty() && failed.executables.empty(), "partial files escaped a failed generation");
    check(other.undo().ok(), "generation disturbed the edit history");
    contains(other.rtlgen(), "top.sv", "[12:0] readValue__query__");
    check(other.redo().ok() && other.assess(Buildable).state == Valid &&
          other.assess(Buildable, options).state == Buildable, "entry-specific buildability after redo");

    // The first project's results must survive later edits and failed builds.
    contains(project.rtlgen(), "sim/top.sv", "[7:0] readValue__query__");
    materialize(replay, work / "returned-sim");
    materialize(rtl, work / "returned-rtl");

    // Staging must copy opaque resource bytes without interpreting their contents.
    Environment resources;
    resources.project_dir = (work / "assets").string();
    resources.assets["data"] = "tables/image.hex";
    fs::create_directories(work / "assets/tables");
    const string bytes("1\0\r\n2\n", 6);
    std::ofstream(work / "assets/tables/image.hex", std::ios::binary) << bytes;
    executeChecked(project, AddImport{{"asset", "data"}});
    executeChecked(project, AddNode{"Counter", {"rom", "rom", {{"name", "table"}, {"data_width", "8"},
                                                              {"size", "4"}, {"init", "data"}}}});
    check(project.simgen().status.code == ErrorCode::IR_IMPORT, "missing asset binding");
    executeChecked(project, SetEnvironment{resources});
    for (const auto &result : {project.simgen(), project.rtlgen()}) {
        contains(result, "tables/image.hex", bytes);
        check(result.files.at("tables/image.hex") == bytes, "changed binary resource");
    }
}
