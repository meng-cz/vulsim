#include "frozen.hpp"
#include "archive.hpp"
#include "capture_checks.hpp"
#include "static/driver_headers.hpp"
#include "static/markers.hpp"
#include "static/runtime.hpp"
#include "component/generator_detail.hpp"
#include "module/resources.hpp"
#include <llvm/Config/llvm-config.h>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>

#include "document_records.hpp"
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(VulArgumentExpression, kind, expression, choices)
namespace vulcomponent {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BuildTarget, backend, route, vendor, family, release)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Dependency, module, version, digest)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Condition, parameter, op, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Files, sources, support)

void to_json(Json &j, const std::shared_ptr<const Metadata> &m) { j = m ? m->value : Json(nullptr); }
void from_json(const Json &j, std::shared_ptr<const Metadata> &m) {
    if (!j.is_null()) m = std::make_shared<Metadata>(j);
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Implementation, id, kind, when_expr, parameters, ports, metadata, when,
                                  source, files, auto_discover, private_modules, rtl_module)
// Paths in this record are package-relative. The live root and extraction
// handles are never serialized.
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Package, module, version, digest, closure_digest, single_file, legacy,
                                  dynamic_interface, interface_file, interface_headers, dependencies,
                                  metadata, artifact_key, simulation, rtl)
}
namespace vulir {
namespace fs = std::filesystem;
using vulcomponent::Json;
using vulcomponent::digest;
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SourceInfo, file, declarations, code, actuals)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Environment, sources, assets, simulation_headers)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Design, document, environment)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BuildRequest, entry, topActuals, target, program, trace_line, break_line,
                                  break_cycles, test_driver, journal, require_reachable, trace_file, break_file)
struct BuildSnapshot::Data {
    BuildRequest request;
    string id;
    string serialized; // Published representation, including snapshotId.
    Json manifest;     // Replay copy with plain model fields.
    std::map<string,string> blobs;
};
const string &BuildSnapshot::id() const { return data_->id; }
const BuildRequest &BuildSnapshot::request() const { return data_->request; }
} // namespace vulir

namespace vulir {
namespace {
constexpr int format = 2;
using Data = BuildSnapshot::Data;

template<class Visitor> void visitDocuments(Json &manifest, Visitor visit) {
    using Pointer = Json::json_pointer;
    visit(manifest.at("design").at("document"), "/design/document");
    for (auto &[name,module] : manifest.at("modules").items())
        visit(module.at("design").at("document"), (Pointer("/modules") / name / "design" / "document").to_string());
    for (auto &[key,unit] : manifest.at("package_units").items())
        visit(unit.at("document"), (Pointer("/package_units") / key / "document").to_string());
}

void require(bool condition, const string &key) {
    if (!condition) throw VulException("VULIR snapshot: " + key);
}
bool matchesString(const Json &value, const string &expected) {
    return value.is_string() && value.get_ref<const string &>() == expected;
}
string read(const fs::path &path) { return detail::CaptureChecks::read(path); }
void write(const fs::path &path, const string &bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    out << bytes;
    out.close();
}
fs::path relative(const string &key) {
    const auto path = outputPath({}, key);
    require(path.lexically_normal().generic_string() == key, "invalid path " + key);
    return path;
}
void blob(Data &data, const string &key, const string &bytes, bool executable) {
    relative(key);
    const auto hash = digest(bytes);
    const Json record{{"digest",hash},{"executable",executable}};
    auto &slot = data.manifest["inputs"][key];
    require(slot.is_null() || slot == record, "conflicting inputs " + key);
    slot = record;
    data.blobs.try_emplace(hash,bytes);
}
void addFile(Data &data, const string &key, const fs::path &path) {
    blob(data,key,read(path),(fs::status(path).permissions() & fs::perms::owner_exec) != fs::perms::none);
}
void logicalSources(Design &design, const string &scope) {
    for (auto &[unit,source] : design.environment.sources)
        source.file = scope + "/" + unit;
    for (auto &[id,origins] : design.document.origins)
        for (auto &origin : origins) if (origin.kind == "text") origin.uri = scope + "/" + id;
}
void checkPackage(const vulcomponent::Package &p, const string &key) {
    require(p.outputPath() == fs::path("components") / key && relative(key).filename() == key,
            "package identity " + key);
    relative(p.interface_file.generic_string());
    for (const auto &path : p.interface_headers) relative(path.generic_string());
    for (const auto *rules : {&p.simulation,&p.rtl}) for (const auto &rule : *rules) {
        relative(rule.source.generic_string());
        for (auto *files : {&rule.files.sources,&rule.files.support,&rule.private_modules})
            for (const auto &file : *files) relative(file.generic_string());
    }
}
} // namespace

BuildSnapshot captureSnapshot(Revision input, BuildOptions options) {
    auto data = std::make_shared<Data>();
    auto &manifest = data->manifest;
    auto &design = input.design;
    const auto &imports = options.imports;
    detail::CaptureChecks checks(input,options);
    detail::Archive archive;
    options.archive = &archive;
    std::map<string,UnitBundle> children;
    const auto analysis = checks.analyze(children);
    const auto &built = analysis.project;
    const auto &target = *analysis.target;
    data->request = {*analysis.entry, options.topActuals, target, options.program, options.trace_line,
                     options.break_line, options.break_cycles,
                     options.test_driver || (!options.release && analysis.entry->harness.has_value()),
                     options.journal, options.require_reachable, !options.trace_file.empty(), !options.break_file.empty()};
    manifest = {{"format",format},{"vulir","0.1"},{"dialect","vulcpp-0.1"},{"llvm",LLVM_VERSION_STRING},
                {"request",data->request},{"slots",imports.slots},{"component_lock",built.component_lock},
                {"test_component",imports.test_component},{"test_instance",imports.test_instance},
                {"bindings",imports.bindings},{"generated",archive.generated},{"packages",Json::object()},
                {"modules",Json::object()},{"resources",Json::object()}};
    // Legacy snapshots replay the original analysis. Keep any private driver
    // headers under their logical include names in the existing input table.
    if ((data->request.test_driver || target.backend == "sim") && !built.test_harness.includedHeaders.empty()) {
        auto stage = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
        const bool sim = target.backend == "sim";
        // Model headers precede private driver includes. Mirror their macro
        // context, while keeping the model bytes in the package archive.
        if (sim)
            for (const auto &[name, files] : built.used_components)
                built.components.at(name)->copyFiles(files, *stage);
        const auto runtime = statics::runtimeFiles(sim, options.journal, statics::harnessUsesTestApi(built.test_harness));
        for (const auto &name : statics::captureDriverHeaders(built, options, *stage, sim, runtime))
            addFile(*data, "driver-headers/" + name, *stage / name);
    } else if (!options.driver_headers.empty()) {
        raiseDiagnostic(failure(ErrorCode::IR_HEADER, "Header binding requires a driver include", "/driver/headers"));
    }
    logicalSources(design, "design");
    manifest["design"] = design;
    for (auto &[name,bundle] : children) {
        logicalSources(bundle.design,bundle.provider);
        manifest["modules"][name] = {{"design",bundle.design},{"selected",bundle.selected}};
    }
    for (auto &[id,unit] : archive.units) logicalSources(unit,"package");
    manifest["package_units"] = archive.units;
    for (const auto &[key,pkg] : built.components) {
        vulcomponent::Package p = *pkg;
        if (p.dynamic_interface) p.interface_file = "schema.vul";
        checkPackage(p,key);
        manifest["packages"][key] = p;
        manifest["packages"][key]["archive"] = pkg->origin.extension() == ".vulcomp";
        if (auto found = built.used_components.find(key); found != built.used_components.end())
            for (auto files : {&found->second.sources,&found->second.support})
                for (const auto &file : *files)
                    addFile(*data,(p.outputPath()/file).generic_string(),p.root/file);
    }
    for (const auto &[key,path] : archive.sources) addFile(*data,key,path);
    for (const auto &[file,logical] : built.component_debug_paths)
        if (!logical.generic_string().starts_with("interfaces/")) addFile(*data,logical.generic_string(),file);
    for (const auto &[key,resource] : built.resources) {
        const auto logical = resource->provider.starts_with("project/") ? "assets/" + key : key;
        blob(*data,logical,resource->bytes,resource->executable);
        manifest["resources"][key] = logical;
        require(digest(read(resource->source)) == resource->digest, "changed resource " + key);
    }
    if (target.backend == "rtl")
        addFile(*data,"config/pipeline-delays.json",options.config_dir/"pipeline-delays.json");
    if (!options.trace_file.empty()) addFile(*data,"config/trace",options.trace_file);
    if (!options.break_file.empty()) addFile(*data,"config/break",options.break_file);
    for (const auto &name : vulcomponent::detail::treeFiles(options.library,{},false))
        addFile(*data,"vullib/" + name,fs::path(options.library)/name);
    checks.verify(built);
    auto encoded = manifest;
    visitDocuments(encoded, [](Json &doc, const string &path) { writeDocumentCodes(doc,path); });
    encoded["unitDigests"]["design"] = digest(encoded.at("design").dump());
    for (const auto *group : {"modules","package_units","packages"})
        for (const auto &[key,value] : encoded.at(group).items())
            encoded["unitDigests"][string(group)+"/"+key] = digest(value.dump());
    data->id = digest(encoded.dump());
    encoded["snapshotId"] = data->id;
    data->serialized = encoded.dump(2);
    return BuildSnapshot(std::move(data));
}

void saveSnapshot(const BuildSnapshot &snapshot, const fs::path &destination) {
    const auto dest = fs::absolute(destination);
    fs::create_directories(dest.parent_path());
    auto stage = vulcomponent::detail::temporaryDirectory(dest.parent_path());
    const auto tree = *stage / "snapshot";
    for (const auto &[hash,bytes] : snapshot.data_->blobs) write(tree/"blobs"/hash,bytes);
    write(tree/"manifest.json",snapshot.data_->serialized);
    if (!fs::exists(dest)) fs::rename(tree,dest);
    else {
        require(fs::is_directory(fs::symlink_status(dest)), "invalid destination " + dest.string());
        if (!fs::is_empty(dest)) {
            // Never exchange an unrelated directory (e.g. a component package
            // with its own manifest.json) with a new snapshot.
            auto previous = loadSnapshot(dest);
            for (const auto &item : fs::directory_iterator(dest / "blobs"))
                require(previous.data_->blobs.contains(item.path().filename().string()),
                        "unrelated file in destination " + item.path().string());
            for (const auto &item : fs::directory_iterator(dest))
                require(item.path().filename() == "blobs" || item.path().filename() == "manifest.json",
                        "unrelated file in destination " + item.path().string());
        }
        if (renameat2(AT_FDCWD,tree.c_str(),AT_FDCWD,dest.c_str(),RENAME_EXCHANGE))
            throw std::system_error(errno,std::generic_category(),"publishing snapshot");
    }
}

BuildSnapshot loadSnapshot(const fs::path &root) {
    auto data = std::make_shared<Data>();
    auto &m = data->manifest;
    data->serialized = read(root/"manifest.json");
    m = parseStrictJson(data->serialized);
    require(m.at("format").is_number_integer() && (m.at("format") == 1 || m.at("format") == format) &&
            m.at("vulir") == "0.1" && m.at("dialect") == "vulcpp-0.1",
            "incompatible manifest version");
    require(m.at("llvm") == LLVM_VERSION_STRING, "incompatible toolchain, expected LLVM " LLVM_VERSION_STRING);
    data->id = m.at("snapshotId");
    m.erase("snapshotId");
    const auto &hashes = m.at("unitDigests");
    require(matchesString(hashes.at("design"), digest(m.at("design").dump())), "invalid design");
    for (const auto *group : {"modules","package_units","packages"})
        for (const auto &[name,_] : m.at(group).items()) {
            const auto key = string(group)+"/"+name;
            require(hashes.contains(key), "missing unit digest " + key);
        }
    for (const auto &[key,hash] : hashes.items()) {
        if (key == "design") continue;
        const auto split = key.find('/');
        const auto &group = m.at(key.substr(0,split));
        const auto name = key.substr(split+1);
        require(group.contains(name) && matchesString(hash, digest(group.at(name).dump())), "invalid unit " + key);
    }
    require(data->id == digest(m.dump()), "manifest digest mismatch");
    // Only the replay copy is normalized. Saving a loaded snapshot preserves
    // its original representation, including v1 strings and mixed code tags.
    const auto version = m.at("format").get<int>();
    visitDocuments(m, [version](Json &doc, const string &path) {
        readDocumentCodes(doc,version,path,true);
    });
    data->request = m.at("request").get<BuildRequest>();
    const auto &target = data->request.target;
    require((target.backend == "sim" || target.backend == "rtl") &&
            (target.route == "native" || (target.backend == "rtl" && target.route == "circt")), "unknown target");
    for (const auto &[key,record] : m.at("packages").items())
        checkPackage(record.get<vulcomponent::Package>(),key);
    for (const auto &[key,source] : m.at("resources").items()) {
        relative(key);
        const auto path = relative(source.get<string>());
        require(m.at("inputs").contains(path.generic_string()), "missing resource " + key);
    }
    for (const auto &[key,artifact] : m.at("generated").items())
        require(m.at("packages").contains(artifact.get<string>()), "missing generated artifact " + key);
    require(fs::is_directory(fs::symlink_status(root/"blobs")), "missing blobs directory");
    for (const auto &[key,record] : m.at("inputs").items()) {
        const string hash = record.at("digest");
        relative(key);
        require(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == string::npos, "digest " + key);
        if (data->blobs.contains(hash)) continue;
        const auto path = root/"blobs"/hash;
        require(fs::is_regular_file(fs::symlink_status(path)), "missing dependency " + key);
        auto bytes = read(path);
        require(digest(bytes) == hash,"damaged dependency " + key);
        data->blobs.emplace(hash,std::move(bytes));
    }
    return BuildSnapshot(std::move(data));
}

FrozenBuild::FrozenBuild(const BuildSnapshot &snapshot, const ReplayHost &host) : state_(std::make_shared<State>()) {
    const auto temp = host.temporaryDirectory.empty() ? fs::temp_directory_path() : fs::absolute(host.temporaryDirectory);
    state_->root = vulcomponent::detail::temporaryDirectory(temp);
    const auto &root = *state_->root;
    const auto &m = snapshot.data_->manifest;
    for (const auto &[key,record] : m.at("inputs").items()) {
        const auto path = root/relative(key);
        write(path,snapshot.data_->blobs.at(record.at("digest").get<string>()));
        if (record.at("executable").get<bool>())
            fs::permissions(path,fs::perms::owner_exec,fs::perm_options::add);
    }
    const auto &r = snapshot.request();
    auto &options = state_->options;
    options.entry = r.entry;
    options.topActuals = r.topActuals;
    options.backend = r.target.backend == "sim" ? VulComponentBackend::Simulation : VulComponentBackend::RTL;
    options.circt = r.target.route == "circt";
    options.release = r.target.release;
    options.test_driver = r.test_driver;
    options.journal = r.journal;
    options.require_reachable = r.require_reachable;
    options.program = r.program;
    options.library = (root/"vullib").string();
    options.config_dir = root/"config";
    options.driver_header_root = root/"driver-headers";
    options.trace_line = r.trace_line;
    options.break_line = r.break_line;
    options.break_cycles = r.break_cycles;
    if (r.trace_file) options.trace_file = (root/"config/trace").string();
    if (r.break_file) options.break_file = (root/"config/break").string();

    detail::Archive archive;
    archive.offline = true;
    auto &imports = options.imports;
    imports.target = r.target;
    m.at("slots").get_to(imports.slots);
    m.at("test_component").get_to(imports.test_component);
    m.at("test_instance").get_to(imports.test_instance);
    m.at("bindings").get_to(imports.bindings);
    m.at("generated").get_to(archive.generated);
    m.at("package_units").get_to(archive.units);
    for (const auto &[key,path] : m.at("resources").items())
        archive.resourceSources[key] = (root / relative(path.get<string>())).string();
    for (const auto &[key,record] : m.at("packages").items()) {
        auto pkg = std::make_shared<vulcomponent::Package>(record.get<vulcomponent::Package>());
        checkPackage(*pkg,key);
        pkg->root = root/pkg->outputPath();
        pkg->origin = record.at("archive").get<bool>() ? fs::path(key+".vulcomp") : pkg->outputPath();
        if (pkg->dynamic_interface) pkg->interface_file = pkg->root/pkg->interface_file;
        pkg->staging = state_->root;
        archive.packages.emplace(key,pkg);
        if (pkg->artifact_key.empty()) imports.candidates[key].push_back(pkg->root);
    }
    Project project;
    auto loaded = project.execute(ReplaceDesign{m.at("design").get<Design>()});
    if (!loaded.ok()) raiseDiagnostic(loaded.status);
    std::map<string,UnitBundle> modules;
    for (const auto &[name,record] : m.at("modules").items()) {
        UnitBundle bundle{projectSourceKey(name),record.at("design").get<Design>(),record.at("selected")};
        require(bundle.selected < bundle.design.document.units.size() && bundle.view().unit.name == name,
                "module identity " + name);
        modules.emplace(name,std::move(bundle));
    }
    project.setLookup([&](const string &name) -> optional<UnitView> {
        auto it = modules.find(name);
        if (it == modules.end()) throw VulException("Missing offline module " + name);
        return it->second.view();
    });
    options.archive = &archive;
    options.events = host.events;
    options.explain = host.explain;
    state_->snapshotId = snapshot.id();
    state_->analysis = project.analyze(options);
    options.archive = nullptr;
    options.events = options.explain = nullptr;
    state_->activity = {archive.describe,archive.generate,archive.cacheHits};
    if (!state_->analysis.ok()) raiseDiagnostic(state_->analysis.status);
    require(matchesString(m.at("component_lock"), state_->analysis.project.component_lock),
            "component resolution mismatch");
}

Navigation FrozenBuild::navigation() const {
    auto result = state_->analysis.navigation();
    result.revision.reset();
    result.snapshotId = state_->snapshotId;
    return result;
}
DesignView FrozenBuild::view() const { return state_->analysis.view(); }

uint64_t FrozenBuild::requestId() const { return state_->analysis.requestId; }
ComponentActivity FrozenBuild::componentActivity() const { return state_->activity; }

FrozenBuild analyzeSnapshot(const BuildSnapshot &snapshot, const BuildRequest *expected, const ReplayHost &host) {
    if (expected) require(Json(*expected) == Json(snapshot.request()), "request mismatch, capture again");
    return FrozenBuild(snapshot,host);
}
} // namespace vulir
