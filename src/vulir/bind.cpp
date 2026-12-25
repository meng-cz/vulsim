#include "bind.hpp"
#include "diagnostic.hpp"
#include "location_error.hpp"
#include "declaration.hpp"
#include "types/specialize.hpp"
#include "elaboration/module_handlers.hpp"
#include "elaboration/versioning.hpp"

#include <algorithm>

namespace vulir {

vector<VulParameterSchema> parameterSchema(UnitView input) {
    const auto &decls = input.unit.decls;
    if (!decls.empty() && decls.front().kind == "interface")
        return vulgeneric::parameterSchema(lowerDeclarations(input, decls.front().decls));
    return vulgeneric::parameterSchema(lowerDeclarations(input));
}

// Import package header symbols before evaluating project headers. Never
// speculate about WHEN conditions or inspect dependencies of other versions.
vector<string> unconditionalChildren(const Unit &unit) {
    const auto decls = selectedBody(unit);
    std::map<string, string> aliases;
    for (const auto &item : decls)
        if (item.kind == "module_alias") aliases.emplace(item.attrs.at("name"), item.attrs.at("module"));
    vector<string> names;
    for (const auto &item : decls) {
        if (item.kind != "instance") continue;
        auto name = item.attrs.at("module");
        std::set<string> seen;
        while (aliases.contains(name) && seen.insert(name).second) name = aliases.at(name);
        names.push_back(name);
    }
    return names;
}

VulBoundModule bindModule(UnitView input, const std::unordered_map<string, string> &global_names,
                         const VulBindingContext &binding, bool preview, optional<UnitView> external) try {
    if (input.unit.kind != "module" && input.unit.kind != "component_interface")
        raiseDiagnostic(failure(ErrorCode::IR_SCOPE, "Expected module or component interface"));
    const bool is_component_interface = preview || input.unit.kind == "component_interface";
    VulErrorContextGuard guard("binding " + input.unit.id + " " + input.unit.name + " " + input.source().file);
    VCPPModuleContext context;
    context.binding = &binding;
    context.temp.name = input.unit.name;
    context.temp.definitionSource = {input.sourceKey,input.unit.id,{}};
    context.temp.filepath = input.source().file;
    const auto &headers = input.environment.simulation_headers;
    if (auto found = headers.find(input.unit.id); found != headers.end())
        context.temp.simulation_headers = found->second;
    context.global_names = &global_names;

    auto apply = [&](const vector<Declaration> &entries) {
        for (const auto &entry : entries) {
            VulErrorContextGuard guard("VULIR " + entry.id);
            withSource(entry.source,{},[&] {
                VCPPModuleHandlerRegistry::instance().run(context, entry);
            });
            for (const auto &port : entry.portNames)
                context.temp.portSources.try_emplace(port,entry.source);
        }
    };
    const auto &nodes = input.unit.decls;
    const bool embedded = !nodes.empty() && nodes.front().kind == "interface";
    const bool public_only = is_component_interface && !binding.legacy_module;
    const bool has_interface = external || embedded || public_only;
    if (has_interface) {
        auto source = external.value_or(input);
        context.temp.filepath = source.source().file;
        VulErrorContextGuard guard{"binding interface " + source.unit.id};
        withSource({source.sourceKey,source.unit.id,{}},{},[&] {
            auto entries = embedded ? lowerDeclarations(input, nodes.front().decls) : lowerDeclarations(source);
            vulgeneric::specialize(entries, context, vulgeneric::Scope::Interface);
            apply(entries);
        });
        context.temp.filepath = input.source().file;
    }
    context.temp.interface_only = is_component_interface;
    if (!is_component_interface || !has_interface) {
        auto entries = lowerDeclarations(input, selectedBody(input.unit));
        vulgeneric::specialize(entries, context, has_interface ? vulgeneric::Scope::Body : vulgeneric::Scope::Module);
        if (has_interface) checkImplementations(entries, context);
        if (is_component_interface) {
            // A flat legacy module also declares its signature on inline bodies.
            std::erase_if(entries, [](const Declaration &e) {
                return e.name != "SERVICE" && e.name != "QUERY" && e.name != "REQUEST" &&
                       e.name != "ASYNCENQ" && e.name != "ASYNCDEQ";
            });
        }
        apply(entries);
    }
    // Resolve slots only after selection. An inactive ROM needs no resource.
    for (auto &rom : context.temp.roms) {
        auto asset = input.environment.assets.find(rom.init_path);
        if (asset == input.environment.assets.end() || asset->second.empty())
            raiseDiagnostic(failure(ErrorCode::IR_IMPORT, "unbound ROM asset " + rom.init_path));
        rom.slot = rom.init_path;
        rom.init_path = asset->second;
        auto legacy = input.environment.discover.find(rom.slot);
        rom.discover = legacy != input.environment.discover.end() && legacy->second == rom.init_path;
    }
    vulgeneric::canonicalizePorts(context.temp, binding.global_bundles);
    return std::move(context.temp);
} catch (...) {
    rethrowWithSource({input.sourceKey,input.unit.id,{}});
}
} // namespace vulir
