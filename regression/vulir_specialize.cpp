// All units are constructed in memory. This test links only to Core.
#include "vulir/bind.hpp"
#include "vulir/validate.hpp"
#include "module/instance.hpp"
#include "module/instantiate.hpp"
#include "types/layout.hpp"

#include <stdexcept>

namespace {
using namespace vulir;

void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error("VULIR specialization check failed: " + message);
}

VulBoundModule specialize(const Unit &unit, const VulBindingContext &binding) {
    validateUnit(unit);
    return bindModule({unit, {}}, {}, binding);
}

void reject(const Unit &unit, const VulBindingContext &binding, const string &error) {
    try {
        specialize(unit, binding);
    } catch (const VulException &e) {
        if (string(e.what()).find(error) != string::npos) return;
        throw;
    }
    throw std::runtime_error("Expected specialization failure " + error);
}

void checkTickBlocks() {
    Node first{"tick", "first"}, last{"tick", "last"};
    first.body = Code{"int n = 1;\n(void)n;"};
    last.body = Code{"(void)2;"};
    Node branch{"when", "enabled", {{"expr", "ENABLE"}}};
    branch.decls = {first};
    Unit unit{"module", "ticks", "Ticks", {branch, last}};
    Environment env;
    auto &source = env.sources[unit.id];
    source.file = "Ticks.vul";
    source.declarations[first.id] = {3, 2};
    source.code[first.id] = {{4, 4}, {5, 4}};
    VulStaticConfigLib config;
    VulStaticBundleLib globals;
    VulArguments args;
    VulBindingContext binding{config, globals, args};
    for (int enabled : {1, 0}) {
        config["ENABLE"] = enabled;
        const auto bound = bindModule({unit, env}, {}, binding);
        VulStaticModuleInstance instance{};
        instantiateModule(instance, bound, config, globals);
        const auto &ticks = instance.tick_blocks;
        check(ticks.size() == (enabled ? 2u : 1u) && ticks.back().codelines.at(0) == "(void)2;" &&
              !ticks.back().declaration_loc.valid() && !ticks.back().codelines_debug.at(0).valid(),
              "tick order and missing locations after WHEN");
        if (enabled) {
            const auto &tick = ticks.front();
            check(tick.declaration_loc.file == "Ticks.vul" && tick.declaration_loc.line == 4 &&
                  tick.declaration_loc.column == 3 && tick.codelines.at(1) == "(void)n;" &&
                  tick.codelines_debug.at(1).line == 6 && tick.codelines_debug.at(1).column == 5,
                  "tick declaration and body coordinates");
        }
    }
}

void checkBundleTypes() {
    Node mode{"enum", "mode", {{"name", "Mode"}}};
    mode.enum_items = {{"Zero", "0"}, {"One"}, {"Tag", "N"}, {"After"}};
    Node row{"alias", "row", {{"name", "Row"}, {"type", "Int<N+1>"}}};
    row.dims = vector<string>{"N", "2"};
    Node packet{"struct", "packet", {{"name", "Packet"}}};
    packet.members = {{"mode", "Mode", {}}, {"rows", "Row", {"N+1"}}};
    Unit unit{"module", "top", "Top", {{"parameter", "n", {{"name", "N"}, {"default", "3"}}},
                                         mode, row, packet}};
    VulStaticConfigLib config;
    VulStaticBundleLib globals;
    VulArguments args;
    VulBindingContext binding{config, globals, args};
    const auto local = specialize(unit, binding);
    check(globals.empty() && local.bundles.at(1).id == "row" && local.bundles[1].dims == row.dims,
          "local type declarations retain order and array shape");
    VulStaticModuleInstance instance{};
    instantiateModule(instance, local, config, globals);
    const auto &items = instance.local_bundles.at(0).enum_members;
    check(items.at(0).has_value && items[0].value == 0 && !items.at(1).has_value &&
          items.at(2).value == 3 && !items.at(3).has_value, "explicit and implicit enum values");
    const auto &alias = instance.local_bundles.at(1);
    check(alias.is_alias && alias.members.at(0).type.toString() == "Int<4>" &&
          alias.members[0].dims == vector<ConfigRealValue>{3, 2}, "static array alias");
    vector<FlatField> leaves;
    uint32_t width = 0;
    flatten_bundle(instance.local_bundles.at(2), instance.local_bundles, "p", width, leaves);
    check(width == 99 && leaves.size() == 25 && leaves[0].enum_type == "Mode" && leaves[0].width == 3 &&
          leaves[1].name == "p.rows[0][0][0]" && leaves[1].offset == 3 && leaves[1].is_fixint &&
          leaves.back().name == "p.rows[3][2][1]" && leaves.back().offset == 95,
          "nested bundle layout and flattened index order");

    // A port promotes the complete type graph, with a distinct layout per binding.
    Node request{"request", "send", {{"name", "send"}}};
    request.fields = {{"arg", "payload", "Packet"}};
    unit.decls.push_back(request);
    for (int n : {3, 5}) {
        args.values["N"] = n;
        const auto bound = specialize(unit, binding);
        vulgeneric::PackedLayout layout(globals);
        const auto &type = layout.type({bound.requests.at(0).fields.at(0).type, 0});
        const auto &values = layout.type({type.fields.at(0).type, 0}).values;
        check(values.at(1).second == 1 && values.at(3).second == uint64_t(n + 1) &&
              type.width == uint32_t(3 + (n + 1) * n * 2 * (n + 1)), "promoted enum and nested arrays");
    }
    check(unit.decls.at(1).enum_items.at(2).value == "N" && unit.decls.at(2).dims == row.dims &&
          unit.decls.at(3).members.at(1).dims.at(0) == "N+1", "specialization modified source types");

    Node off{"when", "off", {{"expr", "false"}}};
    row.dims = vector<string>{"VALUEOF(missing, Width)"};
    off.decls = {row, mode, packet};
    Unit inactive{"module", "inactive", "Inactive", {off}};
    args.values.clear();
    check(specialize(inactive, binding).bundles.empty(), "inactive types resolved unavailable dependencies");
    inactive.decls[0].decls[0].dims = vector<string>{"2+"};
    reject(inactive, binding, "E_CONSTRAINT");
}
} // namespace

void testVulirSpecialize() {
    checkTickBlocks();
    checkBundleTypes();
    Node typed{"module_alias", "typed", {{"name", "Typed"}, {"module", "Base"}}};
    typed.bindings = {{"T", "type", "Int<BASE+4>"}};
    Node sized{"module_alias", "sized", {{"name", "Sized"}, {"module", "Typed"}}};
    sized.bindings = {{"N", "param", "BASE*2"}};
    Node cells{"instance", "cells", {{"name", "cells"}, {"module", "Sized"}, {"clock_domain", "root"}}};
    cells.dims = vector<string>{"2", "2"};
    cells.bindings = {{"ID", "coord", "1"}, {"FAST", "param", "true"}, {"MODE", "option", "NORMAL"}};
    Unit top{"module", "top", "Top", {typed, sized, cells}};

    VulArguments args;
    VulStaticConfigLib config{{"BASE", 3}};
    VulStaticBundleLib bundles;
    VulBindingContext binding{config, bundles, args};
    binding.trace = true;
    vector<ConfigRealValue> coords{1, 0};
    binding.override_indices = &coords;
    VulArgumentExpressions overrides{{"ID", {VulArgumentExpression::Value, "COORD(0)"}},
                                     {"N", {VulArgumentExpression::Value, "ID+BASE"}}};
    binding.overrides = [&](const string &module, const string &name) {
        check(module == "Base" && name == "cells", "override after alias resolution");
        return &overrides;
    };
    const auto bound = specialize(top, binding);
    const auto &inst = bound.instances.at(0);
    check(inst.module_name == "Base" && inst.arguments.types.at("T") == "Int<7>" &&
          inst.arguments.values.at("N") == 6 && inst.arguments.booleans.contains("FAST") &&
          inst.arguments.options.at("MODE") == "NORMAL", "typed arguments across two aliases");
    check(inst.clock_domain == "root" && inst.array_dims == cells.dims.value() &&
          inst.coordinate_bindings.at(0) == std::pair<ConfigRealValue, string>{1, "ID"}, "base shape and axis");
    check(inst.element_binding && inst.element_binding->coordinates == coords, "selected element");
    const auto &variant = inst.element_binding->arguments;
    check(variant.values.at("N") == 4 && variant.values.at("ID") == 1 && variant.trace, "override dependency");
    const auto &n = variant.trace->at("N");
    const auto &id = variant.trace->at("ID");
    check(n.origin == "cli" && n.replaces && n.replaces->alias == "Sized" && n.replaces->expression == "BASE*2",
          "alias provenance");
    check(id.coordinate_axis == 0 && id.replaces && id.replaces->origin == "coordinate" &&
          id.replaces->expression == "COORD(1)", "coordinate provenance");

    VulStaticModuleInstance parent{};
    instantiateModule(parent, bound, config, bundles);
    const auto &child = parent.instances.at("cells");
    check(child.arguments == inst.arguments && child.coordinate_bindings.at(1) == "ID" &&
          child.element_binding && child.element_binding->arguments == variant,
          "instantiation preserves arguments, coordinates and per-element overrides");

    // The same document can be rebound without retaining overrides or trace data.
    binding.trace = false;
    binding.override_indices = nullptr;
    binding.overrides = {};
    const auto plain = specialize(top, binding);
    check(!plain.instances.at(0).element_binding && !plain.instances.at(0).arguments.trace,
          "independent specialization");
    auto cycle = top;
    cycle.decls.front().attrs["module"] = "Sized";
    reject(cycle, binding, "E_CYCLE");
    auto duplicate = top;
    duplicate.decls.back().bindings.push_back({"T", "type", "bool"});
    reject(duplicate, binding, "alias argument already bound");

    // Unselected expressions and declarations require no child export lookup.
    cells.bindings.push_back({"K", "param", "VALUEOF(missing, Never)"});
    Node branch{"when", "off", {{"expr", "false"}}};
    branch.decls.push_back(cells);
    Unit conditional{"module", "conditional", "Conditional", {branch}};
    check(specialize(conditional, binding).instances.empty(), "inactive instance");
    conditional.decls.front().decls.front().bindings.back().value = "INVALID+";
    reject(conditional, binding, "E_CONSTRAINT");
    top.decls.back().bindings.push_back({"K", "param", "true ? 9 : VALUEOF(missing, Never)"});
    check(specialize(top, binding).instances.at(0).arguments.values.at("K") == 9, "short-circuit export");
    top.decls.back().bindings.back().value = "false ? 9 : VALUEOF(missing, Never)";
    reject(top, binding, "E_BIND");
}
