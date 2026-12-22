#pragma once

#include "bundlelib.h"
#include "argument_expressions.hpp"
#include "binding_trace.hpp"
#include <functional>
#include <set>
#include <tuple>

// Caller expressions are evaluated before crossing the template boundary.
// Booleans retain their kind while sharing the legacy numeric evaluator.
struct VulArguments {
    VulStaticConfigLib values;
    map<string, string> types, options;
    std::set<string> booleans;
    std::shared_ptr<VulBindingTrace> trace;
    // The same arguments at two sites may have completely different provenance.
    auto key() const { return std::tie(values, types, options, booleans); }
    auto operator<=>(const VulArguments &other) const { return key() <=> other.key(); }
    bool operator==(const VulArguments &other) const { return key() == other.key(); }
};

// A single test-only exception to the common arguments of an array declaration.
// The resolver materializes this once, including all COORD substitutions.
struct VulElementBinding {
    vector<ConfigRealValue> coordinates;
    VulArguments arguments;
};

struct VulBindings {
    VulStaticConfigLib parameters, derived, exported_values;
    map<string, string> types, options, exported_types;
    std::set<string> booleans;
    std::shared_ptr<VulBindingTrace> trace;
};

struct VulBindingContext {
    const VulStaticConfigLib &global_config;
    VulStaticBundleLib &global_bundles;
    const VulArguments &args;
    std::function<VulBindings(const string &module, const string &child_path, const VulArguments &args)> exports;
    const VulBindings *frozen = nullptr;
    bool legacy_module = false;
    string scope;
    const std::set<string> *global_booleans = nullptr;
    std::function<const VulArgumentExpressions *(const string &module, const string &name)> overrides;
    const vector<ConfigRealValue> *override_indices = nullptr;
    bool trace = false;
};

struct VulParameterSchema {
    string name, kind, default_value;
    vector<string> options;
};
