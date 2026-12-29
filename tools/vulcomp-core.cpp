// JSON entry point shared by the author CLI and editor integrations.
#include "emission/names.hpp"
#include "component_options.hpp"
#include "bundlelib.h"
#include "project.h"
#include "component/package.hpp"
#include "elaboration/definition.hpp"
#include "component/generator_detail.hpp"
#include "cxx_compiler.hpp"
#include "elaboration/session.hpp"
#include "simgen/detail.hpp"
#include "vcpp.hpp"
#include "vulir/diagnostic.hpp"
#include "vulir/document_json.hpp"

#include <fstream>
#include <iostream>
#include <regex>
#include <set>

using namespace vulcomponent;

// One request per complete baseline or patch. Parse the original JSON bytes
// here so duplicate keys are still visible before any merge takes place.
static Json stubPayload(const string &action) {
    auto input = vulir::parseStrictJson(string(std::istreambuf_iterator<char>(std::cin), {}));
    auto require = [](bool valid, const string &path, const string &reason) {
        if (!valid) vulir::raiseDiagnostic(vulir::failure(vulir::ErrorCode::IR_JSON,reason,path));
    };
    if (action == "stub-patch") {
        require(input.is_string(), "/diff", "Expected unified diff text");
        return vulir::writeCodeJson(input.get_ref<const string &>(), vulir::CodePolicy::Auto, "/diff");
    }
    const bool reading = action == "stub-read";
    require(input.is_object(), "", "Expected stub baseline");
    if (!reading) input["format_version"] = 2;
    const auto &version = input["format_version"];
    require(version.is_number_integer() && (version == 1 || version == 2),
            "/format_version", "Unsupported stub baseline version");
    require(input["module"].is_string(), "/module", "Expected module name");
    require(input["active"].is_boolean(), "/active", "Expected boolean");
    require(!input.contains("shared") || input["shared"].is_boolean(), "/shared", "Expected boolean");
    require(input["backends"].is_array(), "/backends", "Expected backend list");
    for (const auto &[i, backend] : input["backends"].items())
        require(backend == "sim" || backend == "rtl", "/backends/" + i, "Expected sim or rtl");
    require(input["bases"].is_object(), "/bases", "Expected file map");
    for (const auto &[key, value] : input.items())
        require(key == "format_version" || key == "module" || key == "active" ||
                key == "shared" || key == "backends" || key == "bases",
                (Json::json_pointer{} / key).to_string(), "Unknown baseline field");

    static const std::set<string> codeFiles{
        ".vul", ".uh", ".utb", ".cpp", ".hpp", ".cc", ".hh", ".h", ".cxx", ".hxx", ".C", ".inl"
    };
    for (auto &[file, value] : input["bases"].items()) {
        const auto path = (Json::json_pointer("/bases") / file).to_string();
        const bool code = codeFiles.contains(fs::path(file).extension().string());
        if (code && reading)
            value = vulir::readCodeJson(value, path, version == 1).text;
        else {
            require(value.is_string(), path, "Expected file text");
            if (code) value = vulir::writeCodeJson(value.get_ref<const string &>(), vulir::CodePolicy::Auto, path);
        }
    }
    return input;
}

// The wizard emits header declarations in source order, including types
// unused by the public ports. Only earlier types are available to each member.
static void validateDraftHeader(const VulStaticBundleLib &bundles) {
    VulStaticBundleLib earlier;
    for (const auto &bundle : bundles) {
        for (const auto &member : bundle.members) {
            uint32_t width = 0;
            vector<FlatField> fields;
            flatten_type_signature(member.type, earlier, "value", width, fields);
            if (!width) throw VulException("Type has no packed bits: " + member.type.toString());
            for (const auto dimension : member.dims)
                if (dimension <= 0 || dimension > UINT32_MAX)
                    throw VulException("Invalid array dimension in " + bundle.name + "." + member.name);
        }
        earlier.push_back(bundle);
    }
}

// Compile the same adapter that a simulation would use, before publishing a
// generated artifact. Only the parent (the provider of REQUESTs) is synthetic.
static void validateCppModel(const Instance &m, const VulStaticProject &project, bool release) {
    auto work = detail::temporaryDirectory(fs::temp_directory_path());
    const auto selected = project.selection(m);
    const auto &pkg = *selected->package;
    const auto &impl = selected->implementation;
    pkg.copyFiles(impl.files,*work);
    auto write = [&](const fs::path &path, const vector<string> &lines) {
        auto file = *work / path;
        fs::create_directories(file.parent_path());
        std::ofstream stream(file);
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        for (auto &line : lines) stream << line;
        stream.close();
    };
    write("header.hpp",simgen::genStaticProjectHeaderCode(project.global_configlib,
          project.global_bundlelib,project.global_helper_codes));
    auto parent = std::make_shared<Instance>();
    parent->module_name = "VulModelCheck";
    parent->instance_path = {"sim"};
    auto check = std::make_shared<Instance>(m);
    check->parent = parent;
    check->instance_path = {"sim","dut"};
    check->instance_decl_name = "dut";
    check->instance_array_indices.clear();
    auto code = simgen::genStaticModuleCodeHpp(ModuleDefinition{{check}},{{check->instance_id,{}}});
    write(emission::simDeclPath(*check),code.decl);
    write(emission::simImplPath(*check),code.impl);
    vector<string> probe = {"#include \"" + emission::simDeclPath(*check) + "\"\n",
                            "class " + emission::concreteClassName(*parent) + " {\npublic:\n"};
    for (const auto &[name,port] : check->requests)
        probe.push_back(port.returnType() + " " + simgen::detail::wrapperName(*check,name) +
                        "(" + port.signatureArgOnly() + ");\n");
    probe.push_back("};\n#include \"" + emission::simImplPath(*check) + "\"\n");
    // An array's adapter is templated. Force instantiation of the index
    // argument, including its handshake, without enumerating all elements.
    for (const auto &[name,port] : check->services)
        if (port.is_arrayed)
            probe.push_back("template " + port.returnType() + " " + emission::concreteClassName(*check) +
                            "::" + name + "<0>(" + port.signatureArgOnly() + ");\n");
    write("check.cpp",probe);

    auto runtime = fs::canonical("/proc/self/exe").parent_path() / "vullib";
    const auto compiler = vulir::cxxCompiler();
    vector<string> argv = {compiler,"-std=c++20","-fsyntax-only","-ferror-limit=5","-Werror=return-type",
                           "-I.","-I" + runtime.string(),"check.cpp"};
    argv.push_back(release ? "-O3" : "-O2");
    for (const auto &source : impl.files.sources) argv.push_back((pkg.outputPath() / source).string());
    auto log = *work / "compile.log";
    try {
        detail::runProcess(std::move(argv),*work,60,log);
    } catch (const VulException &error) {
        std::ifstream stream(log);
        string output(std::istreambuf_iterator<char>(stream),{});
        throw VulException("E_INTERFACE: C++ model " + pkg.module + "::" + impl.id + " (" +
                           compiler + ": " + error.getError().msg + ")\n" + output);
    }
}

static Json run(int argc, char **argv) {
    argparse::ArgumentParser p("vulcomp-core");
    p.add_argument("operation");
    p.add_argument("name").default_value(string{});
    componentOptions(p,true);
    p.add_argument("--backend").default_value(string{});
    p.add_argument("--circt").flag();
    p.add_argument("--release").flag();
    p.add_argument("-o","--out").default_value(string{});
    p.parse_args(argc,argv);
    auto action = p.get<string>("operation");
    if (action == "stub-read" || action == "stub-write" || action == "stub-patch")
        return stubPayload(action);
    auto imports = componentImports(p,true);
    if (action == "list") {
        Json result = Json::array();
        for (const auto &[name,paths] : imports.candidates)
            result.push_back({{"module",name},{"source",paths.front().string()},{"candidates",paths}});
        return result;
    }
    const auto name = p.get<string>("name");
    auto backend = p.get<string>("--backend");
    if (backend.empty()) backend = p.get<bool>("--circt") ? "rtl" : "sim";
    if (backend == "sim" && p.get<bool>("--circt"))
        throw VulException("E_PROVIDER: --circt requires the rtl backend");
    if (backend != "sim" && backend != "rtl") throw VulException("E_PROVIDER: --backend expects sim or rtl");
    imports.target.route = p.get<bool>("--circt") ? "circt" : "native";
    imports.target.release = p.get<bool>("--release");
    VulStaticProject project;
    BuildSession session(project,imports,backend == "sim" ? VulComponentBackend::Simulation : VulComponentBackend::RTL,
                         {}, vulcpp::readPackage);
    VulErrorContextGuard guard("component " + name);
    auto pkg = session.load(name);
    if (action == "unpack") {
        const fs::path dest = p.get<string>("--out");
        if (dest.empty() || fs::exists(dest) || fs::is_symlink(dest))
            throw VulException("E_ARG: unpack destination must be new");
        if (pkg->origin.extension() != ".vulcomp")
            throw VulException("E_ARG: unpack requires a .vulcomp file");
        fs::copy(pkg->root,dest,fs::copy_options::recursive);
        return {{"module",name},{"directory",dest.string()},{"digest",pkg->digest}};
    }
    if (action == "inventory") {
        if (!fs::is_directory(pkg->origin)) throw VulException("E_ARG: pack expects a directory package");
        const auto files = detail::treeFiles(pkg->root,imports.options.cache);
        auto require = [&](const fs::path &path) {
            auto file = detail::relativeFile(path.generic_string()).generic_string();
            if (!std::binary_search(files.begin(),files.end(),file))
                throw VulException("E_DEPENDENCY: missing or excluded from package: " + file);
        };
        const auto &manifest = pkg->metadata->value;
        if (manifest.contains("test")) require(manifest.at("test").get<string>());
        if (pkg->dynamic_interface) require(manifest.at("interface").at("describe").get<string>());
        else require(pkg->interface_file);
        for (const auto &file : pkg->interface_headers) require(file);
        for (const auto *group : {&pkg->simulation,&pkg->rtl})
            for (const auto &impl : *group) {
                require(impl.source);
                for (const auto *list : {&impl.private_modules,&impl.files.support,&impl.files.sources})
                    for (const auto &file : *list) require(file);
            }
        return {{"module",name},{"source",pkg->origin.string()},{"files",files},{"digest",pkg->digest},
                {"backends",{{"sim",!pkg->simulation.empty()},{"rtl",!pkg->rtl.empty()}}}};
    }
    if (action == "legacy-rules") {
        // Use the loader's resource discovery, file order and branch order
        // exactly once. The author CLI adds any interface-dependent mappings.
        if (!pkg->legacy) throw VulException("E_ARG: expected legacy simulation rules");
        Json result = Json::array();
        for (auto rules : {&pkg->simulation,&pkg->rtl}) {
            for (const auto &impl : *rules) {
                const bool rtl = impl.kind == "sv";
                Json rule = {{"id",impl.id},{"kind",impl.kind},{"source",impl.source},
                             {"backend",{rtl ? "rtl" : "sim"}},{"sources",impl.files.sources},
                             {"files",impl.files.support}};
                if (rtl) rule["module"] = impl.rtl_module;
                else rule["private_modules"] = impl.private_modules;
                string condition;
                for (const auto &test : impl.when) {
                    if (!condition.empty()) condition += " && ";
                    condition += "(" + test.parameter + " " + test.op + " " + std::to_string(test.value) + ")";
                }
                if (!condition.empty()) rule["when"] = condition;
                result.push_back(std::move(rule));
            }
        }
        return result;
    }
    if (action == "info") {
        Json backends = Json::array();
        if (!pkg->simulation.empty()) backends.push_back("sim");
        if (!pkg->rtl.empty()) backends.push_back("rtl");
        return {{"backends",backends},{"module",name},{"version",pkg->version},{"source",pkg->origin.string()},
                {"digest",pkg->digest},{"manifest",pkg->metadata->value},
                {"schema",describeParameters(session.publicUnit(*pkg))}};
    }
    parseProjectHeaders(project,{},imports.headers);
    if (action == "preview-new") validateDraftHeader(project.global_bundlelib);
    if (action == "preview-new" || action == "stub-declarations") return session.stub(name);
    return session.inspect(name,action == "explain",action == "generate" || action == "validate",
                           p.get<string>("--out"),[&](const Instance &m) {
        if (m.definition->body == BodyKind::CppModel) validateCppModel(m,project,imports.target.release);
    });
}

int main(int argc, char **argv) {
    try {
        std::cout << run(argc,argv).dump() << '\n';
        return 0;
    } catch (const std::exception &e) {
        const auto diagnostic = vulir::diagnose({},e);
        if (diagnostic.code == vulir::ErrorCode::IR_JSON) {
            const string message = "IR_JSON " + diagnostic.path + ": " + diagnostic.message;
            std::cout << Json{{"error",{{"code","E_CONFLICT"},{"message",message}}}}.dump() << '\n';
            return 1;
        }
        string message = e.what();
        std::regex pattern(R"(\bE_[A-Z_]+\b)");
        string code = "E_ARG";
        for (std::sregex_iterator i(message.begin(), message.end(),pattern), end; i != end; ++i) code = i->str();
        std::cout << Json{{"error",{{"code",code},{"message",message}}}}.dump() << '\n';
        return 1;
    }
}
