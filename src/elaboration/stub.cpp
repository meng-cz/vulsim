#include "stub.hpp"
#include "session.hpp"
#include "rtlgen/common.hpp"
#include "types/specialize.hpp"
#include "vulcpp/common.hpp"
#include "vulcpp/declaration_args.hpp"
#include "vulcpp/versioning.hpp"

#include <set>

namespace vulcomponent {
namespace {
using namespace cppparse;
using namespace rtlgen::detail;

// Use the frontend's attribute rules and RTL pin names here. A concrete
// preview cannot recover a discarded branch, a type alias or a dimension.
Json declarations(const vector<MacroEntry> &entries, const VCPPModuleContext &context) {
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
            item["body"] = declarations(parseNestedMacroEntriesPreservingPositions(entry,context),context);
        } else if (entry.has_body) {
            throw VulException("E_INTERFACE: expected a public declaration without a body");
        } else if (kind == "REQUEST" || kind == "SERVICE") {
            const bool service = kind == "SERVICE";
            VulTempReqServBase port{};
            ReqServParseOptions attrs;
            attrs.allow_handshake = true;
            attrs.allow_priority = service;
            parseReqArgsAndRets(entry.args,1,port,&attrs,kind);
            item["handshake"] = attrs.handshake.value_or(false);
            item["responses"] = port.rets;
            item["dimensions"] = port.port_dims;
            const auto &name = entry.args.at(0);
            auto add = [&](const string &pin, bool input, const string &type) {
                item["pins"].push_back({{"name",pin},{"input",input},{"type",type}});
            };
            add(reqservVldPort(name),service,"bool");
            if (attrs.handshake.value_or(false)) add(reqservRdyPort(name),!service,"bool");
            for (const auto &param : port.param_order) {
                bool arg = param.kind == VulReqServParamKind::Arg;
                const auto &[type,field] = (arg ? port.args : port.rets).at(param.index);
                add(reqservArgPort(name,field),service == arg,type);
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

Json stubDeclarations(const Package &package, const fs::path &interface_file) {
    VCPPModuleContext context;
    context.temp.filepath = interface_file.string();
    auto code = stripComments(readFileLines(context.temp.filepath));
    context.line_mapping = std::move(code.mapping);
    auto entries = findPublicMacroEntries(code.lines);
    std::erase_if(entries, [](const auto &e) { return e.name == "PROJECT"; });
    if (!entries.empty() && entries.front().name == "INTERFACE") {
        entries = parseNestedMacroEntriesPreservingPositions(entries.front(),context);
    } else {
        if (package.single_file)
            throw VulException("E_INTERFACE: single-file stub requires an INTERFACE() block");
        for (auto &e : entries) e = normalizeDeclaration(e,context.getOriginalPosition(e.pos));
    }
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
        result = stubDeclarations(package,src.file);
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
    instantiate(module,draft.module,args);
    auto preview = freeze(src,module);
    if (dynamic) {
        // Only this invocation's describe result is known. Preserve the
        // original describe entry and constrain both providers to its inputs.
        result = stubDeclarations(package,draft.public_file);
        for (const auto *field : {"parameters","types","options"})
            result["specialization"][field] = std::move(preview[field]);
    }
    result["semantic_key"] = preview.at("semantic_key");
    generators.publish();
    return result;
}
} // namespace vulcomponent
