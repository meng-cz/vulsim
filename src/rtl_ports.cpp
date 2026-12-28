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

#include "module/definition.hpp"
#include <limits>
#include <set>

namespace vulcomponent {
bool isSvTie(const string &value) {
    return value == "1'b0" || value == "1'b1";
}

string mappedSvPin(const Definition &def, const string &pin) {
    const auto found = def.pins.find(pin);
    if (found == def.pins.end()) return pin;
    if (isSvTie(found->second)) throw VulException("E_INTERFACE: constant overrides public pin " + pin);
    return found->second;
}

vector<string> svInstance(const Definition &def, const string &instance, vector<string> bindings) {
    // Rename all pins simultaneously, including permutations such as a <-> b.
    std::set<string> used, actual;
    for (auto &binding : bindings) {
        const auto formal = binding.substr(1, binding.find('(') - 1);
        const auto name = mappedSvPin(def, formal);
        used.insert(formal);
        if (!actual.insert(name).second)
            throw VulException("E_INTERFACE: duplicate SV binding of " + name);
        binding.replace(1, formal.size(), name);
    }
    for (const auto &[pin, value] : def.pins) {
        if (isSvTie(value)) {
            if (!actual.insert(pin).second)
                throw VulException("E_INTERFACE: duplicate tie on mapped SV pin " + pin);
            bindings.push_back("." + pin + "(" + value + ")");
        } else if (!used.contains(pin)) {
            throw VulException("E_INTERFACE: unknown VUL pin " + pin);
        }
    }
    for (const auto &[pin,shape] : def.inactive_pins) {
        if (!actual.insert(pin).second)
            throw VulException("E_INTERFACE: duplicate inactive pin " + pin);
        string value;
        if (shape.input) value = shape.array ? "'{default:'0}" : "'0";
        bindings.push_back("." + pin + "(" + value + ")");
    }
    string parameters;
    for (const auto &[parameter, value] : def.rtl_parameters) {
        if (!parameters.empty()) parameters += ", ";
        auto literal = std::to_string(value);
        if (value < std::numeric_limits<int32_t>::min()) literal.insert(1, "64'sd");
        else if (value > std::numeric_limits<int32_t>::max()) literal.insert(0, "64'sd");
        parameters += "." + parameter + "(" + literal + ")";
    }
    vector<string> lines;
    lines.reserve(bindings.size() + 2);
    lines.push_back(def.rtl_module + (parameters.empty() ? "" : " #(" + parameters + ")") +
                    " " + instance + " (\n");
    for (size_t i = 0; i < bindings.size(); ++i)
        lines.push_back("  " + bindings[i] + (i + 1 == bindings.size() ? "\n" : ",\n"));
    lines.push_back(");\n");
    return lines;
}

} // namespace vulcomponent
