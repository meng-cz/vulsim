#include "bindings.hpp"
#include "vulir/document_json.hpp"
#include "vulir/draft.hpp"
#include "vulir/project.hpp"
#include "vulir/static/storage.hpp"
#include "vulir/unit_binding.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <set>

namespace vulir {
namespace {
namespace fs = std::filesystem;
using binding::Identity;
using Json = nlohmann::json;
using vulcomponent::digest;
using enum ErrorCode;

string read(const fs::path &path, const string &field, ErrorCode code) {
    try {
        if (!fs::is_regular_file(fs::symlink_status(path)))
            throw std::runtime_error("expected a regular file");
        std::ifstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(path,std::ios::binary);
        string data(fs::file_size(path),'\0');
        file.read(data.data(),data.size());
        return data;
    } catch (const std::exception &e) {
        raiseDiagnostic(failure(code,"Cannot read " + path.string() + ": " + e.what(),field));
    }
}

[[noreturn]] void contextualize(const std::exception &e, const string &context, const string &label = {}) {
    auto status = diagnose({},e,IR_IMPORT);
    if (!label.empty() && !status.message.starts_with(label + ": "))
        status.message = label + ": " + status.message;
    status.message = context + ": " + status.message;
    raiseDiagnostic(std::move(status));
}

struct Record {
    fs::path path, draft;
    string sourceDigest, draftDigest;
    vector<string> headers;
    std::map<string,string> assets;
};

// Validate host metadata at registration. Only open and decode unit Drafts
// as the elaborator requests them, so inactive variants need no provider.
struct Bindings {
    std::map<Identity,Record> records;
    std::map<fs::path,string> files;
    std::shared_ptr<MissingUnit> missing;
    std::mutex lock;

    void add(const fs::path &path, const vulcomponent::Imports &imports) try {
        const auto bytes = read(path,"",IR_IMPORT);
        const auto j = parseStrictJson(bytes);
        if (!j.is_object()) raiseDiagnostic(failure(IR_IMPORT,"Expected a binding object"));
        if (!j.contains("version") || !j.at("version").is_number_integer() || j.at("version") != 1)
            raiseDiagnostic(failure(IR_IMPORT,"Expected binding version 1","/version"));
        static const std::set<string> fields{"version","package","role","name","source","draft",
            "sourceDigest","draftDigest","implementation","semanticKey","simulationHeaders","assets"};
        for (const auto &[key,_] : j.items())
            if (!fields.contains(key))
                raiseDiagnostic(failure(IR_IMPORT,"Unknown binding field",(Json::json_pointer{} / key).to_string()));
        auto value = [&](const string &key, bool optional = false) -> string {
            if (optional && !j.contains(key)) return {};
            if (!j.contains(key) || !j.at(key).is_string() || j.at(key) == "")
                raiseDiagnostic(failure(IR_IMPORT,"Expected a nonempty string","/"+key));
            return j.at(key);
        };
        Identity id{value("package"),binding::parseRole(value("role")),value("name"),value("source"),
                    value("implementation",true),value("semanticKey",true)};
        id.validate();
        Record record;
        record.path = path;
        const auto draft = value("draft");
        id.check(binding::relativePath(draft),"/draft","Expected a normalized relative path");
        record.draft = path.parent_path() / draft;
        id.check(record.draft != path && fs::weakly_canonical(record.draft) == record.draft,
                 "/draft","Draft cannot alias the binding or follow symlinks");
        for (const auto &root : imports.directories)
            for (const auto &file : {path,record.draft})
                id.check(!binding::inside(root,file),
                         "/draft","Store binding and Draft outside package " + root.string());
        record.sourceDigest = value("sourceDigest");
        record.draftDigest = value("draftDigest");
        id.check(binding::digest(record.sourceDigest),"/sourceDigest","Expected a lowercase SHA-256 digest");
        id.check(binding::digest(record.draftDigest),"/draftDigest","Expected a lowercase SHA-256 digest");
        if (j.contains("simulationHeaders")) {
            const auto &headers = j.at("simulationHeaders");
            id.check(!id.implementation.empty() && id.role != FileRole::Preview && headers.is_array(),
                     "/simulationHeaders","Expected an ordered array for an implementation or private module");
            std::set<string> seen;
            for (const auto &[i,value] : headers.items()) {
                const auto field = "/simulationHeaders/" + i;
                id.check(value.is_string(),field,"Expected a header path");
                const string name = value;
                id.check(id.resourcePath(name) && fs::path(name).extension() == ".hpp" &&
                         seen.insert(name).second,field,"Invalid or repeated package header");
                record.headers.push_back(name);
            }
        }
        if (j.contains("assets")) {
            const auto &assets = j.at("assets");
            id.check(assets.is_object(),"/assets","Expected a ROM slot map");
            for (const auto &[slot,file] : assets.items()) {
                id.check(validId(slot) && file.is_string() && id.resourcePath(file.get<string>()),
                         "/assets","Invalid ROM slot or path");
                record.assets.emplace(slot,file.get<string>());
            }
        }
        auto [it,fresh] = records.emplace(id,std::move(record));
        id.check(fresh,"/source","Duplicate binding, already provided by " + it->second.path.string(),IR_BIND);
        files.emplace(path,digest(bytes));
    } catch (const std::exception &error) {
        contextualize(error,path.string());
    }

    Design load(const vulcomponent::PackageRequest &request) {
        Identity key{request.package.module,request.role,request.name,request.logicalPath,
                     request.owner ? request.owner->implementation.id : "",request.semanticKey};
        auto found = records.find(key);
        // A generated body can use an unqualified binding when it is identical
        // for every request. Described interfaces always require the exact key.
        if (request.owner && !key.semanticKey.empty()) {
            auto generic = key;
            generic.semanticKey.clear();
            auto unqualified = records.find(generic);
            key.check(found == records.end() || unqualified == records.end(),
                      "/semanticKey","Ambiguous qualified and unqualified bindings",IR_BIND);
            if (found == records.end()) found = unqualified;
        }
        if (found == records.end() && missing) {
            key.validate();
            MissingUnit unit{key.role == FileRole::Header,read(request.file,"/source",IR_STALE)};
            Json record = {{"version",1},{"package",key.package},{"role",binding::roleName(key.role)},
                           {"name",key.name},{"source",key.source},{"artifact",unit.artifact()},
                           {"sourceDigest",digest(unit.bytes)}};
            if (!key.implementation.empty()) record["implementation"] = key.implementation;
            if (!key.semanticKey.empty()) record["semanticKey"] = key.semanticKey;
            unit.request = record.dump(2) + "\n";
            std::lock_guard guard(lock);
            *missing = std::move(unit);
        }
        key.check(found != records.end(),"/source","Missing package unit, supply matching --unit-binding",IR_PROVIDER);
        const auto &record = found->second;
        try {
            key.check(digest(read(request.file,"/source",IR_STALE)) == record.sourceDigest,
                      "/sourceDigest","Source changed, re-export the binding",IR_STALE);
            auto bytes = read(record.draft,"/draft",IR_IMPORT);
            key.check(digest(bytes) == record.draftDigest,"/draftDigest","Draft changed, re-export the binding",IR_STALE);
            auto decoded = decodeDraft(bytes);
            if (!decoded.ok()) raiseDiagnostic(decoded.status);
            Design result{std::move(*decoded.value)};
            auto &doc = result.document;
            key.validateUnit(doc);
            auto &env = result.environment;
            const auto &unit = doc.units.front();
            env.sources[unit.id].file = request.file.string();
            key.check(doc.imports.size() == record.assets.size(),"/assets","Expected one path per ROM slot");
            for (const auto &[kind,slot] : doc.imports) {
                key.check(kind == "asset" && record.assets.contains(slot),"/assets","Unbound import " + slot);
                const auto &file = env.assets[slot] = record.assets.at(slot);
                if (!fs::path(file).has_parent_path()) env.discover[slot] = file;
            }
            for (const auto &header : record.headers) {
                const auto file = request.owner->resolveSimulationFile(request.file,header);
                env.simulation_headers[unit.id].push_back((request.package.outputPath() / file).generic_string());
            }
            std::lock_guard guard(lock);
            files.emplace(record.draft,record.draftDigest);
            return result;
        } catch (const std::exception &error) {
            contextualize(error,record.path.string(),key.label());
        }
    }

    void verify() {
        std::lock_guard guard(lock);
        for (const auto &[path,expected] : files)
            if (fs::weakly_canonical(path) != path || digest(read(path,"/draft",IR_STALE)) != expected)
                raiseDiagnostic(failure(IR_STALE,"Binding input changed: " + path.string(),"/draft"));
    }
};
} // namespace

void MissingUnit::publish(const fs::path &destination) const try {
    if (request.empty()) return;
    fs::create_directories(destination.parent_path());
    const auto stage = statics::temporaryDirectory(destination.parent_path());
    auto write = [&](const string &name, const string &data) {
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(*stage / name,std::ios::binary);
        file.write(data.data(),data.size());
        file.close();
    };
    write(artifact(),bytes);
    write("request.json",request);
    if (::renameat2(AT_FDCWD,stage->c_str(),AT_FDCWD,destination.c_str(),RENAME_NOREPLACE))
        throw fs::filesystem_error("Cannot publish missing unit",destination,{errno,std::generic_category()});
} catch (const std::exception &error) {
    raiseDiagnostic(failure(IR_IO,"Cannot export missing unit to " + destination.string() + ": " + error.what()));
}

void bindPackageUnits(BuildOptions &options, const vector<string> &paths, std::shared_ptr<MissingUnit> missing) {
    auto index = std::make_shared<Bindings>();
    index->missing = std::move(missing);
    for (const auto &file : paths)
        index->add(fs::weakly_canonical(fs::absolute(file).parent_path()) / fs::path(file).filename(),options.imports);
    options.packages = [index](const vulcomponent::PackageRequest &r) { return index->load(r); };
    options.providerVersion = [index,previous=options.providerVersion]() -> uint64_t {
        index->verify();
        return previous ? previous() : 0;
    };
}
} // namespace vulir
