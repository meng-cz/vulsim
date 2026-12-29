#include "inputs.hpp"
#include "component/generator_detail.hpp"
#include "markers.hpp"
#include "capture_bridge.hpp"
#include "capture_inputs.hpp"
#include "driver_headers.hpp"
#include "validation.hpp"
#include "vulir/project.hpp"

#include <fstream>

namespace vulir::statics {
namespace fs = std::filesystem;

namespace {
string readBytes(const fs::path &path) {
    if (!fs::is_regular_file(path))
        raiseDiagnostic(failure(ErrorCode::IR_NOT_FOUND, "Missing input " + path.string(), "/files"));
    std::ifstream input;
    input.exceptions(std::ios::badbit | std::ios::failbit);
    input.open(path, std::ios::binary);
    string data(fs::file_size(path), '\0');
    if (!data.empty()) input.read(data.data(), data.size());
    return data;
}

bool executable(const fs::path &path) {
    return (fs::status(path).permissions() & fs::perms::owner_exec) != fs::perms::none;
}

// Keep paths as temporary references until all logical output names are known.
struct InputFiles {
    Blobs &blobs;
    std::map<string, Json> records;

    void add(const string &name, const string &role, const string &bytes, bool exec) {
        const auto hash = vulcomponent::digest(bytes);
        auto [blob, inserted] = blobs.try_emplace(hash, bytes);
        if (!inserted && blob->second != bytes)
            raiseDiagnostic(failure(ErrorCode::IR_IO, "Input digest collision for " + name, "/files"));
        Json item = {{"path",name},{"role",role},{"digest",hash},
                     {"size",std::to_string(bytes.size())},{"executable",exec}};
        auto [file, fresh] = records.emplace(name,item);
        if (!fresh && file->second != item)
            raiseDiagnostic(failure(ErrorCode::IR_IO, "Conflicting input " + name, "/files"));
    }

    void read(const string &name, const string &role, const fs::path &source) {
        add(name,role,readBytes(source),executable(source));
    }

    void finalize(Json &root) {
        auto &files = root["files"] = Json::array();
        std::map<string,string> ids;
        for (auto &[name, record] : records) {
            ids.emplace(name, "F" + std::to_string(files.size()));
            files.push_back(std::move(record));
        }
        auto replace = [&](Json &ref) {
            const auto &path = ref.get_ref<const string &>();
            auto found = ids.find(path);
            if (found == ids.end())
                raiseDiagnostic(failure(ErrorCode::IR_NOT_FOUND, "Missing input " + path, "/files"));
            ref = found->second;
        };
        auto &inputs = root.at("inputs");
        for (auto key : {"timing","lock"}) if (inputs.contains(key)) replace(inputs[key]);
        for (auto key : {"runtime","driverHeaders"})
            if (inputs.contains(key))
                for (auto &file : inputs.at(key)) replace(file);
        for (auto &unit : inputs.at("units"))
            for (auto key : {"sources","support"})
                for (auto &file : unit.at(key)) replace(file);
        for (auto &instance : root.at("instances"))
            for (auto &file : instance.at("assets")) replace(file);
        for (auto &def : root.at("definitions")) {
            auto &impl = def.at("implementation");
            if (impl.contains("entry")) replace(impl.at("entry"));
            if (impl.contains("logic"))
                for (auto &file : impl.at("logic").at("headers")) replace(file);
        }
        if (root.contains("driver"))
            for (auto &header : root.at("driver").at("headers"))
                if (header.contains("file")) replace(header.at("file"));
    }
};

string supportRole(const fs::path &path) {
    auto ext = path.extension();
    return ext == ".hpp" || ext == ".h" || ext == ".svh" || ext == ".vh" ? "header" : "support";
}

} // namespace

void captureInputs(Json &root, Blobs &blobs, const VulStaticProject &project, const BuildOptions &options,
                   const Nodes &nodes, bool sealTiming) {
    const bool sim = root.at("target").at("route") == "sim";
    const bool driver = root.contains("driver");
    InputFiles files{blobs,{}};
    auto &inputs = root["inputs"] = Json::object();
    auto runtime = requiredRuntime(root, driver && harnessUsesTestApi(project.test_harness));
    inputs["runtime"] = runtime;
    for (const auto &path : runtime)
        files.read(path, "runtime", fs::path(options.library) / path.substr(7));
    if (sim) {
        auto plan = resolveObservation(project, options);
        if (plan.enabled) inputs["trace"] = captureTrace(plan, nodes);
    } else if (sealTiming) {
        // Direct emitRtl callers supply a decoded model, whose source may
        // be empty or purely descriptive. Published snapshots always embed it.
        inputs["timing"] = "config/pipeline-delays.json";
        files.read("config/pipeline-delays.json","timing",options.config_dir / "pipeline-delays.json");
    }
    if (!project.component_lock.empty()) {
        inputs["lock"] = "components.lock.json";
        files.add("components.lock.json","lock",project.component_lock,false);
    }

    std::map<string,vector<string>> owners;
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto &instance = root.at("instances").at(i);
        auto &assets = instance["assets"] = Json::object();
        for (const auto &rom : nodes[i]->roms) {
            const auto &res = *rom.resource;
            if (!fs::is_regular_file(res.source) || readBytes(res.source) != res.bytes ||
                executable(res.source) != res.executable)
                raiseDiagnostic(failure(ErrorCode::IR_STALE, "ROM changed: " + res.output,
                                        "/instances/" + std::to_string(i) + "/assets"));
            files.add(res.output,"rom",res.bytes,res.executable);
            assets[rom.slot] = res.output;
        }
        if (const auto component = project.selection(*nodes[i])) {
            auto &list = owners[component->package->outputPath().generic_string()];
            auto def = instance.at("definition").get<string>();
            if (std::find(list.begin(), list.end(), def) == list.end()) list.push_back(def);
        }
    }

    // Capture exactly the files ordinary emission would copy. This also performs
    // the namespace rewrite of generated C++ models once, before hashing.
    auto &units = inputs["units"] = Json::array();
    std::map<fs::path,string> private_headers;
    for (const auto &[name,selection] : project.used_components) {
        const auto &package = *project.components.at(name);
        for (const auto &file : selection.support) {
            if (supportRole(file) != "header") continue;
            const auto source = package.root / file;
            private_headers.emplace(source,vulcomponent::digest(readBytes(source)));
        }
    }
    auto stage = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
    for (const auto &unit : copyCompilationInputs(project,*stage)) {
        units.push_back({{"owners",owners.at(unit.component_dir)},{"sources",unit.sources},
                         {"support",unit.support},{"includeDirs",unit.include_dirs}});
        for (const auto &file : unit.sources) files.read(file, sim ? "cpp" : "sv", *stage / file);
        for (const auto &file : unit.support) files.read(file, supportRole(file), *stage / file);
    }
    for (const auto &[file,hash] : private_headers)
        if (vulcomponent::digest(readBytes(file)) != hash)
            raiseDiagnostic(failure(ErrorCode::IR_STALE, "Changed header " + file.string(), "/inputs/units"));
    // Variants depend on the verified ROM paths and local evaluation order.
    // Plan once before driver preprocessing and final file ID assignment.
    captureTree(root, project, nodes);
    if (driver) {
        const auto paths = captureDriverHeaders(project, options, *stage, sim, runtime, &root.at("instances"));
        if (!paths.empty()) inputs["driverHeaders"] = paths;
        for (const auto &name : paths) files.read(name, "header", *stage / name);
        auto &headers = root.at("driver")["headers"] = Json::array();
        for (const auto &name : project.test_harness.includedHeaders) {
            if (paths.contains(name)) headers.push_back({{"kind","file"},{"file",name}});
            else headers.push_back({{"kind","system"},{"name",name}});
        }
    } else if (!options.driver_headers.empty()) {
        raiseDiagnostic(failure(ErrorCode::IR_HEADER, "Header binding requires a driver", "/driver"));
    }
    files.finalize(root);
}

} // namespace vulir::statics
