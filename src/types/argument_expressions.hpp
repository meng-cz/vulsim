#pragma once

#include <map>
#include <string>
#include <vector>

// Keep CLI bindings as source expressions until the caller's symbols and
// types are available. Only evaluated VulArguments cross a module boundary.
struct VulArgumentExpression {
    enum Kind { Value, Type, Option } kind;
    std::string expression;
    std::vector<std::string> choices;
};
using VulArgumentExpressions = std::map<std::string, VulArgumentExpression>;
