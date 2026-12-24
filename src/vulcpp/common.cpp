// Copyright (c) 2025 Meng Chengzhen, in Shandong University
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "common.hpp"

#include "../stringop.hpp"
#include <cctype>

using namespace stringop;

string parsePathMacroArg(const string &raw_arg) {
    string arg = trim(raw_arg);
    if (arg.size() >= 2) {
        char first = arg.front();
        char last = arg.back();
        if ((first == '"' && last == '"') || (first == '<' && last == '>')) {
            return arg.substr(1, arg.size() - 2);
        }
    }
    return arg;
}

pair<string, string> parseParameterOverrideArg(
    const string &raw_arg,
    const string &macro_name
) {
    auto attr = parseKeyValueArg(raw_arg);
    if (!attr) {
        throw VulException(macro_name + " parameter override expects PARAM(name)=value, got '" + raw_arg + "'");
    }
    string param_name = trim(attr->first);
    string param_value = trim(attr->second);
    if (param_name.size() <= 7 || !param_name.starts_with("PARAM(") || param_name.back() != ')')
        throw VulException(macro_name + " parameter override expects PARAM(name)=value");
    param_name = trim(param_name.substr(6, param_name.size() - 7));
    if (param_name.empty() || param_value.empty()) {
        throw VulException(macro_name + " has invalid parameter override '" + raw_arg + "'");
    }
    return {std::move(param_name), std::move(param_value)};
}
