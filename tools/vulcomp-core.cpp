// JSON entry point shared by the author CLI and editor integrations.
#include "component_options.hpp"
#include "bundlelib.h"
#include "project.h"
#include "component/package.hpp"
#include "elaboration/definition.hpp"
#include "component/generator_detail.hpp"
#include "elaboration/session.hpp"
#include "simgen/detail.hpp"
#include "vcpp.hpp"

#include <fstream>
#include <iostream>
#include <regex>

using namespace vulcomponent;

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
    const auto &pkg = *m.component->package;
    const auto &impl = m.component->implementation;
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
    write(check->simDeclPath(),code.decl);
    write(check->simImplPath(),code.impl);
    vector<string> probe = {"#include \"" + check->simDeclPath() + "\"\n",
                            "class " + parent->simConcreteClassName() + " {\npublic:\n"};
    for (const auto &[name,port] : check->requests)
        probe.push_back(port.returnType() + " " + simgen::detail::wrapperName(*check,name) +
                        "(" + port.signatureArgOnly() + ");\n");
    probe.push_back("};\n#include \"" + check->simImplPath() + "\"\n");
    // An array's adapter is templated. Force instantiation of the index
    // argument, including its handshake, without enumerating all elements.
    for (const auto &[name,port] : check->services)
        if (port.is_arrayed)
            probe.push_back("template " + port.returnType() + " " + check->simConcreteClassName() +
                            "::" + name + "<0>(" + port.signatureArgOnly() + ");\n");
    write("check.cpp",probe);

    auto runtime = fs::canonical("/proc/self/exe").parent_path() / "vullib";
    vector<string> argv = {"g++","-std=c++20","-fsyntax-only","-fmax-errors=5","-Werror=return-type",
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
                           error.getError().msg + ")\n" + output);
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
    auto imports = componentImports(p,true);
    auto action = p.get<string>("operation");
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
        string message = e.what();
        std::regex pattern(R"(\bE_[A-Z_]+\b)");
        string code = "E_ARG";
        for (std::sregex_iterator i(message.begin(), message.end(),pattern), end; i != end; ++i) code = i->str();
        std::cout << Json{{"error",{{"code",code},{"message",message}}}}.dump() << '\n';
        return 1;
    }
}
