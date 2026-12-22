#include "creator.hpp"
#include "generator_detail.hpp"
#include "vulcpp/module_parser.hpp"
#include "vulcpp/project_parser.hpp"

#include <json/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>

namespace vulcomponent {
namespace {

namespace fs = std::filesystem;

struct ValidationDirectory {
    fs::path path;

    ValidationDirectory() {
        auto pattern = (fs::temp_directory_path() / "vul-comp-creater-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw VulException("Cannot create temporary validation directory");
        path = pattern;
    }

    ~ValidationDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

void writeFile(const fs::path &path, const std::string &text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << text;
    file.close();
}

void checkName(const std::string &name, const std::string &field) {
    static const std::regex identifier("[A-Za-z_][A-Za-z0-9_]*");
    if (!std::regex_match(name, identifier) || name.starts_with("__vul_"))
        throw VulException("Invalid " + field + ": '" + name + "'");
}

void checkField(const std::string &text, const std::string &field) {
    if (text.find_first_not_of(" \t") == std::string::npos ||
        text.find_first_of(";{}\r\n") != std::string::npos ||
        text.find("//") != std::string::npos || text.find("/*") != std::string::npos)
        throw VulException("Invalid " + field + ": '" + text + "'");
}

std::string transaction(const CreatorPort &port) {
    std::string result = port.kind == CreatorPortKind::Request ? "REQUEST(" : "SERVICE(";
    result += port.name;
    if (port.handshake) result += ", handshake=true";
    if (!port.dimensions.empty()) {
        checkField(port.dimensions, "transaction dimensions");
        result += ", dims=[" + port.dimensions + "]";
    }
    if (!port.priority.empty()) {
        checkField(port.priority, "service priority");
        result += ", priority=" + port.priority;
    }
    std::set<std::string> names;
    for (const auto &arg : port.arguments) {
        checkName(arg.name, "transaction argument name");
        checkField(arg.type, "transaction argument type");
        if (!names.insert(arg.name).second)
            throw VulException("Duplicate argument '" + arg.name + "' in " + port.name);
        result += std::string(arg.response ? ", RESP(" : ", ARG(") + arg.type + ") " + arg.name;
    }
    return result + ")";
}

uint32_t packedWidth(const VulStaticTypeSignature &type, const VulStaticBundleLib &bundles) {
    uint32_t width = 0;
    std::vector<FlatField> fields;
    flatten_type_signature(type, bundles, "value", width, fields);
    if (width == 0) throw VulException("Type has no packed bits: " + type.toString());
    return width;
}

void validateHeaderTypes(const VulStaticBundleLib &bundles) {
    VulStaticBundleLib earlier;
    for (const auto &bundle : bundles) {
        for (const auto &member : bundle.members) {
            // Generated declarations use the same order as the package header.
            // Check against earlier types before the recursive packing pass.
            packedWidth(member.type, earlier);
            for (const auto dimension : member.dims)
                if (dimension <= 0 || dimension > UINT32_MAX)
                    throw VulException("Invalid array dimension in " + bundle.name + "." + member.name);
        }
        earlier.push_back(bundle);
    }
}

std::string readText(const fs::path &path) {
    std::ifstream file(path);
    if (!file) throw VulException("Cannot read generated file " + path.string());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

} // namespace

std::vector<TemplateFile> previewComponent(const ComponentDraft &draft) {
    checkName(draft.module, "module name");
    std::string interface;
    for (const auto &param : draft.parameters) {
        checkName(param.name, "parameter name");
        checkField(param.value, "parameter default");
        interface += "PARAMETER(" + param.name + ", " + param.value + ");\n";
    }
    for (const auto &port : draft.ports) {
        checkName(port.name, "port name");
        if (port.isAsync()) {
            interface += port.kind == CreatorPortKind::AsyncEnq ? "ASYNCENQ(" : "ASYNCDEQ(";
            interface += port.name;
            if (!port.type.empty()) {
                checkField(port.type, "async element type");
                interface += ", type=" + port.type;
            }
            if (!port.width.empty()) {
                checkField(port.width, "async width");
                interface += ", width=" + port.width;
            }
            interface += ");\n";
            continue;
        }
        if (port.kind == CreatorPortKind::Query) {
            checkField(port.type, "query return type");
            interface += "QUERY(" + port.name + ", " + port.type + ");\n";
        } else {
            interface += transaction(port) + ";\n";
        }
    }

    // Use the CLI's symbolic rendering, including parameter bindings, port
    // shapes, inherited bodies, and the baseline needed for later updates.
    const ValidationDirectory validation;
    const auto source = validation.path / "source";
    const auto output = validation.path / "out";
    const auto log = validation.path / "stub.log";
    const auto cli = fs::read_symlink("/proc/self/exe").parent_path() / "vulcomp";
    const auto header_file = source / "header.uh";
    writeFile(header_file, draft.header);
    writeFile(source / "interface.vul", interface);
    const nlohmann::json manifest = {
        {"format_version", 1}, {"module", draft.module}, {"version", "1.0.0"},
        {"interface", "interface.vul"}, {"interface_headers", {"header.uh"}}
    };
    writeFile(source / "manifest.json", manifest.dump(2) + "\n");

    VulStaticProject project;
    auto header = parseTempModule(draft.module, header_file.string(), &project.global_names, true);
    importGlobalHeaderModule(project, header);
    validateHeaderTypes(project.global_bundlelib);
    std::vector<std::string> command{"python3", cli.string(), "stub", draft.module,
                                     "-c", source.string(), "-o", output.string()};
    if (!draft.rtl) command.insert(command.end(), {"--backend", "sim"});
    try {
        detail::runProcess(std::move(command), validation.path, 30, log);
    } catch (const VulException &error) {
        throw VulException("vulcomp stub: " + error.getError().msg + "\n" + readText(log));
    }
    const auto active = readText(output / "manifest.stub.json");
    const std::string state_path = ".vulcomp-stubs.json";
    auto state = nlohmann::json::parse(readText(output / state_path));
    state["active"] = true;
    state["bases"].erase("manifest.stub.json");
    state["bases"]["manifest.json"] = active;
    std::vector<TemplateFile> files{
        {"manifest.json", active}, {"header.uh", draft.header},
        {"interface.vul", std::move(interface)}, {state_path, state.dump(2) + "\n"}
    };
    const std::string sim = "sim/" + draft.module + ".vul";
    const std::string rtl = "rtl/" + draft.module + ".sv";
    files.push_back({sim, readText(output / sim)});
    if (draft.rtl) files.push_back({rtl, readText(output / rtl)});
    return files;
}

void writeComponent(const fs::path &directory, const std::vector<TemplateFile> &files) {
    if (!fs::create_directory(directory))
        throw VulException("Output directory already exists: " + directory.string());
    try {
        for (const auto &file : files) writeFile(directory / file.path, file.text);
    } catch (...) {
        std::error_code error;
        fs::remove_all(directory, error);
        throw;
    }
}

} // namespace vulcomponent
