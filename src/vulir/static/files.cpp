#include "validation.hpp"
#include "markers.hpp"
#include "runtime.hpp"

#include <sstream>

namespace vulir::statics {
namespace fs = std::filesystem;

std::set<string> requiredRuntime(const Json &root, bool test_api) {
    const auto &target = root.at("target");
    return runtimeFiles(target.at("route") == "sim", target.at("journal"), test_api);
}

namespace {
void checkInclude(const string &name, const string &where = "/driver/headers") {
    const fs::path path(name);
    if (name.empty() || name.find_first_of("<>\\\r\n") != string::npos || name.find('\0') != string::npos ||
        path.has_root_path() || path.generic_string() != name || path.filename().empty() ||
        std::find(path.begin(),path.end(),".") != path.end() ||
        std::find(path.begin(),path.end(),"..") != path.end())
        raiseDiagnostic(failure(ErrorCode::IR_HEADER, "Invalid header path " + name, where));
}

// Legacy v1 directories had no explicit transitive private header list.
vector<string> quotedIncludes(const string &source) {
    vector<string> names;
    std::istringstream lines(source);
    string line;
    while (std::getline(lines,line)) {
        std::string_view rest(line);
        auto skip = [&](std::string_view token) {
            auto pos = rest.find_first_not_of(" \t");
            if (pos == string::npos || !rest.substr(pos).starts_with(token)) return false;
            rest.remove_prefix(pos + token.size());
            return true;
        };
        if (!skip("#") || !skip("include") || !skip("\"")) continue;
        auto end = rest.find('"');
        if (end == string::npos) continue;
        names.emplace_back(rest.substr(0,end));
        checkInclude(names.back());
    }
    return names;
}

using Names = std::set<string>;
const auto &text(const Json &j) { return j.get_ref<const string &>(); }

void require(bool ok, const string &path, const string &reason) {
    if (!ok) raiseDiagnostic(failure(ErrorCode::IR_BIND,reason,path));
}

// A missing or extraneous test header changes the output, even when no
// generated simulation has yet been compiled.
bool testApi(const Json &root) {
    if (!root.contains("driver")) return false;
    const auto &driver = root.at("driver");
    if (usesTestApi(assembleBlock(driver.at("globals"))) ||
        usesTestApi(assembleBlock(driver.at("simulation")))) return true;
    for (const auto &service : driver.at("services"))
        if (usesTestApi(assembleBlock(service.at("body")))) return true;
    return false;
}

struct Closure {
    const Json &files;
    Names used;
    const string &take(const Json &id, const string &path, const string &role, bool support = false) {
        auto index = staticIndex<'F'>(id);
        require(index < files.size(),path,"Missing input " + text(id));
        const auto &file = files.at(index);
        require(file.at("role") == role || (support && file.at("role") == "header"),
                path,"Unexpected role for " + text(id) + ", expected " + role);
        used.insert(text(id));
        return text(file.at("path"));
    }
};
} // namespace

void validateInputs(const Json &root, const Blobs &blobs) {
    const auto &inputs = root.at("inputs");
    const auto &defs = root.at("definitions");
    const auto &instances = root.at("instances");
    const bool sim = root.at("target").at("route") == "sim";
    Closure refs{root.at("files"),{}};
    auto expected = requiredRuntime(root,testApi(root));
    size_t n = 0;
    for (const auto &file : inputs.at("runtime")) {
        auto path = "/inputs/runtime/" + std::to_string(n++);
        const auto &name = refs.take(file,path,"runtime");
        require(expected.erase(name),path,"Unexpected or duplicate runtime file " + name);
    }
    if (!expected.empty())
        raiseDiagnostic(failure(ErrorCode::IR_NOT_FOUND,"Missing " + *expected.begin(),"/inputs/runtime"));
    require(sim != inputs.contains("timing"),"/inputs/timing","Timing input required only for RTL");
    if (!sim)
        require(refs.take(inputs.at("timing"),"/inputs/timing","timing") == "config/pipeline-delays.json",
                "/inputs/timing","Incorrect timing path");
    if (inputs.contains("lock"))
        require(refs.take(inputs.at("lock"),"/inputs/lock","lock") == "components.lock.json",
                "/inputs/lock","Incorrect lock path");

    std::map<string,Names> owned, slots;
    Names external, compiled;
    for (size_t i = 0; i < inputs.at("units").size(); ++i) {
        const auto &unit = inputs.at("units").at(i);
        auto path = "/inputs/units/" + std::to_string(i);
        Names owners, names;
        for (const auto &id : unit.at("owners")) {
            require(staticIndex<'D'>(id) < defs.size() && owners.insert(text(id)).second,
                    path + "/owners","Missing or duplicate owner " + text(id));
        }
        require(!owners.empty(),path + "/owners","Compilation unit requires an owner");
        for (string field : {"sources","support"}) {
            size_t j = 0;
            for (const auto &id : unit.at(field)) {
                auto loc = path + "/" + field + "/" + std::to_string(j++);
                bool support = field == "support";
                const auto &name = refs.take(id,loc,support ? "support" : sim ? "cpp" : "sv",support);
                require(name.starts_with("components/"),loc,"Expected component file " + name);
                require(compiled.insert(text(id)).second,loc,"Repeated compilation input " + name);
                names.insert(name);
                for (const auto &owner : owners) {
                    owned[owner].insert(text(id));
                    if (!support) external.insert(owner);
                }
            }
        }
        require(!names.empty(),path,"Empty compilation unit");
        Names dirs;
        for (const auto &dir : unit.at("includeDirs")) {
            auto prefix = text(dir) + "/";
            auto match = names.lower_bound(prefix);
            require(dirs.insert(text(dir)).second && match != names.end() && match->starts_with(prefix),
                    path + "/includeDirs","Unoccupied or duplicate include directory " + text(dir));
        }
    }
    if (!inputs.at("units").empty()) require(inputs.contains("lock"),"/inputs/lock","Missing component lock");
    for (size_t i = 0; i < defs.size(); ++i) {
        const auto &impl = defs.at(i).at("implementation");
        auto id = "D" + std::to_string(i);
        auto path = "/definitions/" + std::to_string(i) + "/implementation";
        if (impl.at("kind") == "externalSV") {
            require(!sim && external.contains(id),path,"Missing SystemVerilog source for " + id);
            continue;
        }
        const auto &logic = impl.at("logic");
        const auto &headers = logic.at("headers");
        require(sim || headers.empty(),path + "/logic/headers","Simulation headers on RTL route");
        for (const auto &header : headers) {
            refs.take(header,path + "/logic/headers","header");
            require(owned[id].contains(text(header)),path + "/logic/headers","Unowned header " + text(header));
        }
        if (impl.at("kind") == "cppModel")
            require(sim && std::find(headers.begin(),headers.end(),impl.at("entry")) != headers.end(),
                    path + "/entry","C++ entry must be included by its implementation");
        for (const auto &obj : logic.at("objects"))
            if (obj.at("kind") == "rom") slots[id].insert(text(obj.at("slot")));
    }
    for (size_t i = 0; i < instances.size(); ++i) {
        const auto &inst = instances.at(i);
        const auto &assets = inst.at("assets");
        const auto &needed = slots[text(inst.at("definition"))];
        auto path = "/instances/" + std::to_string(i) + "/assets";
        require(assets.size() == needed.size(),path,"ROM asset count differs from required slots");
        for (const auto &slot : needed) {
            require(assets.contains(slot),path,"Missing ROM slot " + slot);
            refs.take(assets.at(slot),path,"rom");
        }
    }
    const bool sealed = inputs.contains("driverHeaders");
    Names privateHeaders;
    if (sealed) {
        const auto &list = inputs.at("driverHeaders");
        require(root.contains("driver") && !list.empty(),"/inputs/driverHeaders","Expected private driver headers");
        for (const auto &[i,id] : list.items()) {
            auto path = "/inputs/driverHeaders/" + i;
            const auto &name = refs.take(id,path,"header");
            require(privateHeaders.empty() || *privateHeaders.rbegin() < name,path,"Duplicate or unsorted driver header");
            privateHeaders.emplace_hint(privateHeaders.end(),name);
        }
    }
    if (root.contains("driver")) {
        vector<string> pending;
        size_t i = 0;
        for (const auto &header : root.at("driver").at("headers")) {
            auto path = "/driver/headers/" + std::to_string(i++);
            const bool file = header.contains("file");
            const auto where = path + (file ? "/file" : "/name");
            const auto &name = file ? refs.take(header.at("file"),where,"header") : text(header.at("name"));
            checkInclude(name,where);
            if (sealed)
                require(privateHeaders.contains(name) == file,where,
                        file ? "Driver root missing from header list" : "Private driver header marked as system");
            else if (file) pending.push_back(name);
        }
        std::map<string,size_t> headers;
        if (!pending.empty())
            for (size_t i = 0; i < refs.files.size(); ++i)
                if (refs.files.at(i).at("role") == "header") headers.emplace(text(refs.files.at(i).at("path")),i);
        Names visited;
        while (!pending.empty()) {
            auto name = std::move(pending.back());
            pending.pop_back();
            if (!visited.insert(name).second || name.starts_with("components/")) continue;
            auto id = headers.at(name);
            refs.used.insert("F" + std::to_string(id));
            for (const auto &dep : quotedIncludes(blobs.at(text(refs.files.at(id).at("digest"))))) {
                auto local = (std::filesystem::path(name).parent_path() / dep).generic_string();
                if (headers.contains(local)) pending.push_back(local);
                else if (headers.contains(dep)) pending.push_back(dep);
                else raiseDiagnostic(failure(ErrorCode::IR_NOT_FOUND,"Missing " + dep + " in " + name,
                                             "/files/" + std::to_string(id)));
            }
        }
    }
    for (size_t i = 0; i < refs.files.size(); ++i)
        if (!refs.used.contains("F" + std::to_string(i)))
            raiseDiagnostic(failure(ErrorCode::IR_UNREACHABLE,"Unreferenced input " + text(refs.files.at(i).at("path")),
                                    "/files/" + std::to_string(i)));
    if (inputs.contains("trace")) {
        require(sim,"/inputs/trace","Tracing requires simulation");
        validateTrace(root);
    }
}
} // namespace vulir::statics
