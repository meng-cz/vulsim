#include "frozen.hpp"
#include "archive.hpp"
#include "component/generator_detail.hpp"
#include "module/resources.hpp"
#include <llvm/Config/llvm-config.h>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>

// The bundled JSON header disables optional::from_json when implicit
// conversions are enabled. Decode null explicitly, including optional<bool>.
namespace nlohmann {
template<class T> struct adl_serializer<std::optional<T>> {
    static void from_json(const json &j, std::optional<T> &v) {
        if (j.is_null()) v.reset();
        else v.emplace(j.get<T>());
    }
    static void to_json(json &j, const std::optional<T> &v) {
        if (v) j = *v;
        else j = nullptr;
    }
};
}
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
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Code, text, lang)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Member, name, type, dims)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(EnumItem, name, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Field, role, name, type)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Binding, name, form, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Child, name, indices)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Endpoint, port, child)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(AsyncRef, port, child, queue, side)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(KeyHash, type, expr)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Node, kind, id, attrs, handshake, debug, dims, fields, bindings, members,
                                  enum_items, items, hash, child, from, to, left, right, body, reset, init,
                                  decls, endpoints, states)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Unit, kind, id, name, decls, dependencies, actuals, includes)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Entry, top, harness)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Import, kind, slot)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Position, line, column)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Origin, kind, uri, start, end, object, field)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Document, units, entry, imports, origins, format, version, dialect)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SourceInfo, file, declarations, code, actuals)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Environment, sources, assets, simulation_headers)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Design, document, environment)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BuildRequest, entry, topActuals, target, program, trace_line, break_line,
                                  break_cycles, test_driver, journal, require_reachable, trace_file, break_file)
struct BuildSnapshot::Data {
    BuildRequest request;
    string id;
    Json manifest;
    std::map<string,string> blobs;
};
const string &BuildSnapshot::id() const { return data_->id; }
const BuildRequest &BuildSnapshot::request() const { return data_->request; }
} // namespace vulir

namespace vulir {
namespace {
constexpr int format = 1;
using Data = BuildSnapshot::Data;

void require(bool condition, const string &key) {
    if (!condition) throw VulException("VULIR snapshot: " + key);
}
bool matchesString(const Json &value, const string &expected) {
    return value.is_string() && value.get_ref<const string &>() == expected;
}
string read(const fs::path &path) {
    require(fs::is_regular_file(fs::symlink_status(path)), "missing file " + path.string());
    std::ifstream in(path, std::ios::binary);
    string bytes(fs::file_size(path), '\0');
    require(bool(in.read(bytes.data(),bytes.size())), "cannot read " + path.string());
    return bytes;
}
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
using FileIndex = std::map<string,fs::file_time_type>;
FileIndex indexFiles(const fs::path &root, const vulcomponent::Imports &imports) {
    FileIndex result;
    if (root.empty()) return result;
    for (auto it = fs::recursive_directory_iterator(fs::canonical(root)); it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_directory()) {
            if (imports.directories.contains(it->path()) || it->path() == imports.options.cache)
                it.disable_recursion_pending();
        } else if (it->is_regular_file()) result.emplace(it->path().string(),it->last_write_time());
    }
    return result;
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
    const auto generation = options.providerVersion ? options.providerVersion() : input.generation;
    const auto index = indexFiles(design.environment.project_dir, imports);
    const auto libraryDigest = vulcomponent::detail::treeDigest(options.library);
    std::map<fs::path,string> checks;
    auto remember = [&](const fs::path &path) {
        if (!path.empty()) checks.emplace(path,digest(read(path)));
    };
    if (options.backendFor(design.document) == VulComponentBackend::RTL)
        remember(options.config_dir/"pipeline-delays.json");
    remember(options.trace_file);
    remember(options.break_file);
    detail::Archive archive;
    options.archive = &archive;
    std::map<string,UnitBundle> children;
    Project project;
    auto replaced = project.execute(ReplaceDesign{design});
    if (!replaced.ok()) raiseDiagnostic(replaced.status);
    project.setLookup([&](const string &name) -> optional<UnitView> {
        if (!input.lookup) return {};
        auto child = input.lookup(name);
        if (!child) return {};
        if (!design.environment.project_dir.empty() && !child->source().file.empty() &&
            fs::is_regular_file(child->source().file)) remember(child->source().file);
        auto bundle = UnitBundle::own("project/" + name, *child);
        return children.emplace(name, std::move(bundle)).first->second.view();
    });
    const auto analysis = project.analyze(options);
    if (!analysis.ok()) raiseDiagnostic(analysis.status);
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
    for (const auto &[file,logical] : built.component_debug_sources)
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
    require(libraryDigest == vulcomponent::detail::treeDigest(options.library), "runtime changed during capture");
    for (const auto &[key,pkg] : built.components) {
        if (!pkg->artifact_key.empty()) continue;
        auto path = pkg->single_file ? pkg->origin : pkg->root;
        require(vulcomponent::detail::treeDigest(path,imports.options.cache,true) == pkg->digest,
                "changed component " + key);
    }
    for (const auto &[file,hash] : checks)
        require(digest(read(file)) == hash, "changed input " + file.string());
    require(index == indexFiles(design.environment.project_dir, imports), "project files changed during capture");
    require(!options.providerVersion || options.providerVersion() == generation, "provider changed during capture");
    manifest["unitDigests"]["design"] = digest(manifest.at("design").dump());
    for (const auto *group : {"modules","package_units","packages"})
        for (const auto &[key,value] : manifest.at(group).items())
            manifest["unitDigests"][string(group)+"/"+key] = digest(value.dump());
    data->id = digest(manifest.dump());
    return BuildSnapshot(std::move(data));
}

void saveSnapshot(const BuildSnapshot &snapshot, const fs::path &destination) {
    const auto dest = fs::absolute(destination);
    fs::create_directories(dest.parent_path());
    auto stage = vulcomponent::detail::temporaryDirectory(dest.parent_path());
    const auto tree = *stage / "snapshot";
    for (const auto &[hash,bytes] : snapshot.data_->blobs) write(tree/"blobs"/hash,bytes);
    auto manifest = snapshot.data_->manifest;
    manifest["snapshotId"] = snapshot.id();
    write(tree/"manifest.json",manifest.dump(2));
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
    m = Json::parse(read(root/"manifest.json"));
    require(m.at("format") == format && m.at("vulir") == "0.1" && m.at("dialect") == "vulcpp-0.1",
            "incompatible manifest version");
    require(m.at("llvm") == LLVM_VERSION_STRING, "incompatible toolchain, expected LLVM " LLVM_VERSION_STRING);
    data->id = m.at("snapshotId");
    m.erase("snapshotId");
    const auto &hashes = m.at("unitDigests");
    require(matchesString(hashes.at("design"), digest(m.at("design").dump())), "invalid design");
    for (const auto &[key,hash] : hashes.items()) {
        if (key == "design") continue;
        const auto split = key.find('/');
        const auto &group = m.at(key.substr(0,split));
        const auto name = key.substr(split+1);
        require(group.contains(name) && matchesString(hash, digest(group.at(name).dump())), "invalid unit " + key);
    }
    require(data->id == digest(m.dump()), "manifest digest mismatch");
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
        UnitBundle bundle{"project/" + name,record.at("design").get<Design>(),record.at("selected")};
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
    state_->analysis = project.analyze(options);
    options.archive = nullptr;
    options.events = options.explain = nullptr;
    state_->activity = {archive.describe,archive.generate,archive.cacheHits};
    if (!state_->analysis.ok()) raiseDiagnostic(state_->analysis.status);
    require(matchesString(m.at("component_lock"), state_->analysis.project.component_lock),
            "component resolution mismatch");
}

DesignView FrozenBuild::view() const { return state_->analysis.view(); }

uint64_t FrozenBuild::requestId() const { return state_->analysis.requestId; }
ComponentActivity FrozenBuild::componentActivity() const { return state_->activity; }

FrozenBuild analyzeSnapshot(const BuildSnapshot &snapshot, const BuildRequest *expected, const ReplayHost &host) {
    if (expected) require(Json(*expected) == Json(snapshot.request()), "request mismatch, capture again");
    return FrozenBuild(snapshot,host);
}
} // namespace vulir
