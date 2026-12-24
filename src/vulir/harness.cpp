#include "bind.hpp"
#include "arguments.hpp"
#include "declaration.hpp"
#include "elaboration/context.hpp"
#include "module/instance.hpp"
#include "project.h"
#include "types/layout.hpp"
#include "types/specialize.hpp"

namespace vulir {

// Resolve Main's actuals in the caller's scope before elaborating Top.
// Defaults inside Top must not affect the caller's expressions.
static VulArguments evaluate(const vector<Binding> &actuals, const string &id, const SourceInfo &source,
                             VulStaticProject &project, bool trace_bindings) {
    auto parameters = lowerActuals(actuals, id, source);
    if (parameters.empty()) return {};
    VCPPModuleContext caller;
    caller.temp.filepath = source.file;
    VulArguments empty;
    VulBindingContext binding{project.global_configlib, project.global_bundlelib, empty};
    binding.global_booleans = &project.global_booleans;
    binding.trace = trace_bindings;
    caller.binding = &binding;
    vulgeneric::specialize(parameters, caller, vulgeneric::Scope::Test);
    auto &bindings = caller.temp.bindings;
    return {std::move(bindings.parameters), std::move(bindings.types), std::move(bindings.options),
            std::move(bindings.booleans), std::move(bindings.trace)};
}

VulArguments bindTopArguments(optional<UnitView> harness, const vector<Binding> &request,
                              VulStaticProject &project, bool trace) {
    VulArguments result;
    if (harness) result = evaluate(harness->unit.actuals, harness->unit.id, harness->source(), project, trace);
    if (request.empty()) return result;
    std::set<string> names;
    for (const auto &[name, form, value] : request) {
        if (!names.insert(name).second || value.empty() ||
            (form != "int" && form != "bool" && form != "option" && form != "type"))
            throw VulException("E_ARG: duplicate or invalid top argument " + name);
    }
    auto extra = evaluate(request, "request", {}, project, trace);
    for (const auto &name : names) {
        if (!result.values.contains(name) && !result.types.contains(name) && !result.options.contains(name)) continue;
        auto equal = [&](const auto &left, const auto &right) {
            return left.contains(name) && right.contains(name) && left.at(name) == right.at(name);
        };
        if (!equal(result.types, extra.types) && !equal(result.options, extra.options) &&
            !(equal(result.values, extra.values) && result.booleans.contains(name) == extra.booleans.contains(name)))
            throw VulException("E_ARG: conflicting request and harness bindings for " + name);
    }
    result.values.merge(extra.values);
    result.types.merge(extra.types);
    result.options.merge(extra.options);
    result.booleans.merge(extra.booleans);
    if (!result.trace) result.trace = extra.trace;
    else if (extra.trace) result.trace->merge(*extra.trace);
    return result;
}

// The complete Top is now available, including any public type exports.
// A harness may exercise only a subset of its ports. Both emitters consume
// the checked static signatures with the harness's own parameter names.
VulStaticTestHarnessModule bindHarness(UnitView input, const VulStaticProject &project) {
    const auto &top = *project.top_module_instance;
    const auto &config = project.global_configlib;
    auto resolve = [&](VulStaticTypeSignature type) {
        const auto &name = type.type;
        if (name.starts_with("TYPEOF(") && name.ends_with(')')) {
            const auto args = splitTopLevelCsv(name.substr(7, name.size() - 8));
            if (args.size() != 2 || args.front() != "top" || !top.bindings.exported_types.contains(args[1]))
                throw VulException("E_BIND: " + name + " in a test signature requires TYPEOF(top, public_type)");
            type = parseTypeSignature(top.bindings.exported_types.at(args[1]), config);
        }
        return vulgeneric::canonicalType(type, project.global_bundlelib);
    };
    auto bindTransaction = [&](const Node &node, const auto &ports, const string &kind, const string &peer) {
        const auto &name = node.attrs.at("name");
        const auto label = "TestMain " + kind + " '" + name + "'";
        const auto found = ports.find(name);
        if (found == ports.end())
            throw VulException(label + " not found in top module " + peer + "s");
        VulBoundPort port{name, node.dims.value_or(vector<string>{}), node.fields,
                          node.handshake.value_or(node.attrs.contains("ready"))};
        auto signature = staticalizeReqServ(port, config);
        for (auto &arg : signature.args) arg.type = resolve(arg.type);
        for (auto &ret : signature.rets) ret.type = resolve(ret.type);
        if (!signature.match(found->second))
            throw VulException(label + " signature mismatch with top module " + peer);
        return signature;
    };

    VulStaticTestHarnessModule test;
    test.includedHeaders = input.unit.includes;
    for (const auto &node : input.unit.decls) {
        VulErrorContextGuard guard("VULIR " + node.id);
        if (node.kind == "global" || node.kind == "simulation") {
            auto entry = lowerBody(node, input.source());
            auto locations = bodyDebugLocs(input.source().file, entry);
            if (node.kind == "global") {
                test.globalCodes.insert(test.globalCodes.end(), entry.body.begin(), entry.body.end());
                test.globalCodes_debug.insert(test.globalCodes_debug.end(), locations.begin(), locations.end());
            } else {
                test.test_codelines = std::move(entry.body);
                test.test_codelines_debug = std::move(locations);
            }
            continue;
        }
        const auto &name = node.attrs.at("name");
        if (node.kind == "request") {
            test.requests.emplace(name, bindTransaction(node, top.services, "REQUEST", "service"));
        } else if (node.kind == "service") {
            VulTestService service{bindTransaction(node, top.requests, "SERVICE", "request")};
            auto entry = lowerBody(node, input.source());
            if (node.attrs.contains("ready")) {
                service.cond = node.attrs.at("ready");
                service.cond_debug = debugLocation(input.source().file, entry.pos);
            }
            service.codelines = std::move(entry.body);
            test.service_order.push_back(name);
            test.services.emplace(name, std::move(service));
        } else if (node.kind == "query") {
            auto type = resolve(parseTypeSignature(node.attrs.at("type"), config));
            const auto found = top.queries.find(name);
            if (found == top.queries.end())
                throw VulException("TestMain QUERY '" + name + "' not found in top module queries");
            if (type != found->second.ret_type)
                throw VulException("TestMain QUERY '" + name + "' return type mismatch with top module query");
            test.queries.emplace(name, VulStaticQuery{name, std::move(type), node.debug.value_or(false)});
        } else throw VulException("Unsupported test harness declaration: " + node.kind);
    }
    return test;
}

} // namespace vulir
