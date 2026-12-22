#pragma once

#include "vulcpp/context.hpp"

struct VulStaticProject;

namespace vulgeneric {

enum class Scope { Interface, Body, Module, Test };

// Header CONFIG values keep their kind when forwarded as actual arguments.
pair<ConfigRealValue, bool> evaluateHeaderConstant(const string &expression,
    const VulStaticConfigLib &values, const std::set<string> &booleans);

// Specialize one declaration scope. Branches are syntax checked first, then
// only active declarations are registered in the enclosing symbol table.
void specialize(vector<cppparse::MacroEntry> &entries, VCPPModuleContext &context, Scope scope);

VulArguments evaluateArguments(VulStaticProject &project, const VulArgumentExpressions &bindings);

void canonicalizePorts(VulTempModule &module, const VulStaticBundleLib &globals);

vector<VulParameterSchema> parameterSchema(const vector<cppparse::MacroEntry> &entries);

} // namespace vulgeneric
