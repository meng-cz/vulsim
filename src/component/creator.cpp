#include "creator.hpp"
#include "rtlgen/common.hpp"
#include "vulcpp/module_parser.hpp"
#include "vulcpp/project_parser.hpp"

#include <json/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <regex>
#include <set>
#include <sstream>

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

std::string transaction(const CreatorPort &port, bool implementation) {
    std::string result = port.kind == CreatorPortKind::Request ? "REQUEST(" : "SERVICE(";
    result += port.name;
    if (port.handshake) result += implementation ? ", ready=false" : ", handshake=true";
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

std::string rtlLiteral(int64_t value) {
    if (value == std::numeric_limits<int64_t>::min()) return "64'sh8000000000000000";
    return (value < 0 ? "-64'sd" : "64'sd") + std::to_string(value < 0 ? -value : value);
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

std::string makeRtl(const ComponentDraft &draft, const VulStaticModuleInstance &module,
                    const VulStaticBundleLib &bundles) {
    using namespace rtlgen::detail;
    std::ostringstream rtl;
    rtl << "// TODO: Implement the component behavior.\n"
        << "// Port widths and dimensions use the VUL parameter defaults.\n"
        << "// TODO: Express parameter-dependent sizes and defaults in terms of the RTL parameters.\n"
        << "`timescale 1ns/1ps\n\nmodule " << draft.module;
    if (!draft.parameters.empty()) {
        rtl << " #(\n";
        for (size_t i = 0; i < draft.parameters.size(); ++i) {
            const auto &param = draft.parameters[i];
            rtl << "    parameter logic signed [63:0] " << param.name << " = "
                << rtlLiteral(module.local_parameters.at(param.name))
                << (i + 1 == draft.parameters.size() ? "\n" : ",\n");
        }
        rtl << ")";
    }
    rtl << " (\n    input logic clk,\n    input logic rstn";

    std::set<std::string> names{"clk", "rstn"};
    auto emit = [&](bool input, const std::string &name, uint32_t width, const std::string &dims) {
        if (!names.insert(name).second) throw VulException("Duplicate generated RTL port: " + name);
        rtl << ",\n    " << (input ? "input" : "output") << " logic ";
        if (width > 1) rtl << "[" << width - 1 << ":0] ";
        rtl << name << dims;
    };

    for (const auto &port : draft.ports) {
        if (port.kind == CreatorPortKind::Query) {
            emit(false, queryPort(port.name), packedWidth(module.queries.at(port.name).ret_type, bundles), "");
            continue;
        }
        if (port.isAsync()) {
            const auto &p = module.async_ports.at(port.name);
            if (p.type.type.empty() || !p.width)
                throw VulException("RTL template needs explicit type and width for ASYNC port " + port.name);
            for (const auto &pin : asyncPins(p.enq, p.width, packedWidth(p.type, bundles)))
                emit(pin.input, asyncPortBase(port.name) + pin.name, pin.width, "");
            continue;
        }
        const bool service = port.kind == CreatorPortKind::Service;
        const auto &signature = (service ? module.services : module.requests).at(port.name);
        const auto dims = signature.is_arrayed ? "[" + std::to_string(signature.array_size) + "]" : "";
        emit(service, reqservVldPort(port.name), 1, dims);
        if (signature.has_handshake) emit(!service, reqservRdyPort(port.name), 1, dims);
        for (const auto &arg : signature.args)
            emit(service, reqservArgPort(port.name, arg.name), procArg(arg, bundles).width, dims);
        for (const auto &ret : signature.rets)
            emit(!service, reqservArgPort(port.name, ret.name), procArg(ret, bundles).width, dims);
    }
    rtl << "\n);\n\n    // TODO: Drive the outputs and implement state and reset behavior.\nendmodule\n";
    return rtl.str();
}

} // namespace

std::vector<TemplateFile> previewComponent(const ComponentDraft &draft) {
    checkName(draft.module, "module name");
    std::string interface;
    std::string implementation = "// Implement the public declarations from interface.vul here.\n\n";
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
            const auto signature = "QUERY(" + port.name + ", " + port.type + ")";
            interface += signature + ";\n";
            implementation += signature + " {\n    // TODO: Return the current query value.\n    return {};\n}\n\n";
        } else {
            interface += transaction(port, false) + ";\n";
            if (port.kind == CreatorPortKind::Service) {
                implementation += transaction(port, true) + " {\n    // TODO: Implement the service";
                implementation += port.handshake ? " and replace ready=false.\n" : ".\n";
                for (const auto &arg : port.arguments)
                    if (arg.response) implementation += "    " + arg.name + " = {};\n";
                implementation += "}\n\n";
            }
        }
    }
    implementation += "TICK_IMPL() {\n    // TODO: Implement the per-cycle behavior.\n}\n";

    const ValidationDirectory validation;
    const auto header_file = validation.path / "header.uh";
    const auto interface_file = validation.path / "interface.vul";
    const auto simulation_file = validation.path / (draft.module + ".vul");
    writeFile(header_file, draft.header);
    writeFile(interface_file, interface);
    writeFile(simulation_file, implementation);

    VulStaticProject project;
    auto header = parseTempModule(draft.module, header_file.string(), &project.global_names, true);
    importGlobalHeaderModule(project, header);
    validateHeaderTypes(project.global_bundlelib);
    auto source = parseTempModule(draft.module, simulation_file.string(), &project.global_names,
                                  false, false, interface_file.string());
    VulStaticModuleInstance instance{};
    instantiateModule(instance, source, {}, project.global_configlib, project.global_bundlelib);
    for (const auto &[name, port] : instance.requests) {
        for (const auto &arg : port.args) packedWidth(arg.type, project.global_bundlelib);
        for (const auto &ret : port.rets) packedWidth(ret.type, project.global_bundlelib);
    }
    for (const auto &[name, port] : instance.services) {
        for (const auto &arg : port.args) packedWidth(arg.type, project.global_bundlelib);
        for (const auto &ret : port.rets) packedWidth(ret.type, project.global_bundlelib);
    }
    for (const auto &[name, query] : instance.queries) packedWidth(query.ret_type, project.global_bundlelib);

    const std::string sim_path = "sim/" + draft.module + ".vul";
    const std::string rtl_path = "rtl/" + draft.module + ".sv";
    nlohmann::ordered_json manifest = {
        {"format_version", 1}, {"module", draft.module}, {"simulation", {{"source", sim_path}}}
    };
    if (draft.rtl) manifest["rtl"] = {{"source", rtl_path}};
    std::vector<TemplateFile> files{
        {"manifest.json", manifest.dump(2) + "\n"}, {"header.uh", draft.header},
        {"interface.vul", std::move(interface)}, {sim_path, std::move(implementation)}
    };
    if (draft.rtl) files.push_back({rtl_path, makeRtl(draft, instance, project.global_bundlelib)});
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
