#include "stub.hpp"
#include "session.hpp"
#include "rtl_ports.hpp"
#include "types/specialize.hpp"
#include "vulir/arguments.hpp"
#include "ports.hpp"

#include <set>

namespace vulcomponent {
namespace {
using vulir::Declaration;
using namespace rtlgen::detail;

// Use the frontend's attribute rules and RTL pin names here. A concrete
// preview cannot recover a discarded branch, a type alias or a dimension.
Json declarations(const vector<Declaration> &entries, const VCPPModuleContext &context) {
    Json result = Json::array();
    // Required type parameters may have no concrete preview yet. Diagnose
    // duplicate names in the same branch even in purely symbolic mode.
    std::set<string> ports;
    for (const auto &entry : entries) {
        const auto &kind = entry.name;
        VulErrorContextGuard guard{"stub " + kind + " at " + context.getOriginalPosition(entry.pos)};
        if ((kind == "SERVICE" || kind == "REQUEST" || kind == "QUERY" ||
             kind == "ASYNCENQ" || kind == "ASYNCDEQ") && !ports.insert(entry.args.at(0)).second)
            throw VulException("E_INTERFACE: duplicate public port " + entry.args.at(0));
        Json item = {{"kind",kind},{"args",entry.args}};
        if (kind == "WHEN") {
            if (!entry.has_body) throw VulException("E_INTERFACE: WHEN requires a body");
            item["body"] = declarations(entry.nested,context);
        } else if (entry.has_body) {
            throw VulException("E_INTERFACE: expected a public declaration without a body");
        } else if (kind == "REQUEST" || kind == "SERVICE") {
            const bool service = kind == "SERVICE";
            VulBoundPort port;
            ReqServParseOptions attrs;
            attrs.allow_handshake = true;
            attrs.allow_priority = service;
            bindSignature(entry, port, attrs);
            // Only the external authoring protocol needs textual field arguments.
            if (entry.dims) {
                string shape = "dims=[";
                for (size_t i = 0; i < entry.dims->size(); ++i) {
                    if (i) shape += ", ";
                    shape += entry.dims->at(i);
                }
                item["args"].push_back(shape + "]");
            }
            for (const auto &field : entry.fields)
                item["args"].push_back((field.role == "arg" ? "ARG(" : "RESP(") + field.type + ") " + field.name);
            item["handshake"] = attrs.handshake.value_or(false);
            item["responses"] = Json::array();
            item["dimensions"] = port.port_dims;
            const auto &name = entry.args.at(0);
            auto add = [&](const string &pin, bool input, const string &type) {
                item["pins"].push_back({{"name",pin},{"input",input},{"type",type}});
            };
            add(reqservVldPort(name),service,"bool");
            if (attrs.handshake.value_or(false)) add(reqservRdyPort(name),!service,"bool");
            for (const auto &field : port.fields) {
                const bool arg = field.role == "arg";
                if (!arg) item["responses"].push_back({field.type, field.name});
                add(reqservArgPort(name, field.name), service == arg, field.type);
            }
        } else if (kind == "QUERY") {
            item["pins"].push_back({{"name",queryPort(entry.args.at(0))},{"input",false},
                                    {"type",entry.args.at(1)}});
        } else if (kind == "ASYNCENQ" || kind == "ASYNCDEQ") {
            // Only names and directions are structural. The actual lane count
            // and packed width can be supplied later by the parent queue.
            for (const auto &pin : asyncPins(kind == "ASYNCENQ",1,1)) {
                const string type = pin.name == "count" || pin.name == "fire" ? pin.type : "";
                item["pins"].push_back({{"name",asyncPortBase(entry.args.at(0)) + pin.name},
                                        {"input",pin.input},{"type",type}});
            }
        }
        result.push_back(std::move(item));
    }
    return result;
}
} // namespace

Json stubDeclarations(const Package &package, UnitView input) {
    VCPPModuleContext context;
    context.temp.filepath = input.source().file;
    auto entries = vulir::lowerDeclarations(input);
    if (!entries.empty() && entries.front().name == "INTERFACE") {
        auto interface = std::move(entries.front().nested);
        entries = std::move(interface);
    } else if (package.single_file)
        throw VulException("E_INTERFACE: single-file stub requires an INTERFACE() block");
    Json manifest = package.metadata->value;
    manifest["format_version"] = 1;
    manifest["version"] = package.version;
    manifest["module"] = package.module;
    if (!package.dynamic_interface)
        manifest["interface"] = package.single_file ? "interface.vul" : package.interface_file.generic_string();
    if (package.legacy) manifest["interface_headers"] = package.interface_headers;
    return {{"declarations",declarations(entries,context)},{"single",package.single_file},
            {"source",package.origin.string()},
            {"manifest",std::move(manifest)}};
}

Json BuildSession::stub(const string &name) {
    auto src = resolve(name,{});
    const auto &package = *src.package;
    const bool dynamic = package.dynamic_interface;
    Json result;
    if (!dynamic) {
        result = stubDeclarations(package, publicUnit(package));
        // Symbolic templates with a required type have no default preview.
        if (imports.bindings.empty()) {
            for (const auto &entry : result.at("declarations")) {
                if (entry.at("kind") == "TYPE_PARAMETER" && entry.at("args").size() == 1) {
                    result["semantic_key"] = nullptr;
                    return result;
                }
            }
        }
    }
    VulErrorContextGuard guard(dynamic ? "dynamic describe for stub" : "validating stub parameters");
    const auto args = vulgeneric::evaluateArguments(project,inputs(package));
    const auto &draft = parse(src,args,true);
    Instance module{};
    module.module_name = name;
    module.instance_path = {name};
    instantiate(module,draft.module);
    auto preview = freeze(src,module);
    if (dynamic) {
        // Only this invocation's describe result is known. Preserve the
        // original describe entry and constrain both providers to its inputs.
        result = stubDeclarations(package, publicUnit(package, draft.public_file, draft.semanticKey));
        for (const auto *field : {"parameters","types","options"})
            result["specialization"][field] = std::move(preview[field]);
    }
    result["semantic_key"] = preview.at("semantic_key");
    generators.publish();
    return result;
}
} // namespace vulcomponent
