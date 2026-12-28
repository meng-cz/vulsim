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

#pragma once

#include "errormsg.hpp"
#include "module/instance.hpp"
#include "emission_project.hpp"
#include "trace.hpp"

#include <cctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

struct VulBreakConditionSpec {
    std::string user_signal_ref;
    std::string runtime_signal_name;
    std::string expected_bits;
    std::string expected_display;
    std::string comparison;
    bool is_signed;
    bool require_sample;
};

struct VulBreakPointSpec {
    std::string expr_text;
    std::vector<VulBreakConditionSpec> conditions;
};

inline std::string breakpointTrimCopy(const std::string &s) {
    size_t l = 0;
    while (l < s.size() && std::isspace(static_cast<unsigned char>(s[l]))) ++l;
    size_t r = s.size();
    while (r > l && std::isspace(static_cast<unsigned char>(s[r - 1]))) --r;
    return s.substr(l, r - l);
}

inline std::vector<std::string> breakpointSplitTopLevelAndClauses(const std::string &expr) {
    std::vector<std::string> parts;
    size_t start = 0;
    int depth = 0;
    for (size_t i = 0; i < expr.size(); ++i) {
        if (expr[i] == '(') ++depth;
        else if (expr[i] == ')') { if (--depth < 0) throw VulException("Unbalanced parentheses in breakpoint expression: " + expr); }
        else if (depth == 0 && i + 1 < expr.size() && expr[i] == '&' && expr[i + 1] == '&') {
            parts.push_back(breakpointTrimCopy(expr.substr(start, i - start)));
            i += 1;
            start = i + 1;
        }
    }
    if (depth != 0) {
        throw VulException("Unbalanced parentheses in breakpoint expression: " + expr);
    }
    parts.push_back(breakpointTrimCopy(expr.substr(start)));
    return parts;
}

inline std::string breakpointStripOneLayerParens(const std::string &expr) {
    std::string s = breakpointTrimCopy(expr);
    if (s.size() < 2 || s.front() != '(' || s.back() != ')') {
        return s;
    }
    int depth = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '(') ++depth;
        else if (s[i] == ')') --depth;
        if (depth == 0 && i + 1 < s.size()) {
            return s;
        }
    }
    return breakpointTrimCopy(s.substr(1, s.size() - 2));
}

inline std::string breakpointDecimalToBits(std::string digits, uint32_t width) {
    digits = breakpointTrimCopy(digits);
    if (digits.empty()) {
        throw VulException("Empty decimal literal in breakpoint");
    }
    for (char ch : digits) {
        if (!std::isdigit(static_cast<unsigned char>(ch))) {
            throw VulException("Invalid decimal literal in breakpoint: " + digits);
        }
    }
    if (digits == "0") {
        return std::string(width, '0');
    }
    std::string bits_rev;
    while (!(digits.size() == 1 && digits[0] == '0')) {
        int carry = 0;
        std::string next;
        next.reserve(digits.size());
        for (char ch : digits) {
            int cur = carry * 10 + (ch - '0');
            int q = cur / 2;
            carry = cur % 2;
            if (!next.empty() || q != 0) {
                next.push_back(static_cast<char>('0' + q));
            }
        }
        bits_rev.push_back(static_cast<char>('0' + carry));
        digits = next.empty() ? "0" : next;
        if (bits_rev.size() > width) {
            throw VulException("Breakpoint literal exceeds traced signal width");
        }
    }
    std::string bits(width, '0');
    for (size_t i = 0; i < bits_rev.size(); ++i) {
        bits[width - 1 - i] = bits_rev[i];
    }
    return bits;
}

inline std::string breakpointParseLiteralToBits(const std::string &literal, uint32_t width) {
    const std::string value = breakpointTrimCopy(literal);
    if (value.empty()) {
        throw VulException("Empty breakpoint literal");
    }
    if (value[0] == '-') {
        throw VulException("Negative breakpoint literals are not supported: " + value);
    }
    if (value.starts_with("0b") || value.starts_with("0B")) {
        const std::string digits = value.substr(2);
        if (digits.empty()) throw VulException("Invalid binary literal in breakpoint: " + value);
        for (char ch : digits) {
            if (ch != '0' && ch != '1') {
                throw VulException("Invalid binary literal in breakpoint: " + value);
            }
        }
        const auto length = digits.size() - std::min(digits.find('1'), digits.size());
        if (length > width) {
            throw VulException("Breakpoint literal exceeds traced signal width");
        }
        return std::string(width - length, '0') + digits.substr(digits.size() - length);
    }
    if (value.starts_with("0x") || value.starts_with("0X")) {
        const std::string digits = value.substr(2);
        if (digits.empty()) throw VulException("Invalid hexadecimal literal in breakpoint: " + value);
        std::string bits;
        bits.reserve(digits.size() * 4);
        for (char ch : digits) {
            uint32_t v = 0;
            if (ch >= '0' && ch <= '9') v = static_cast<uint32_t>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') v = 10U + static_cast<uint32_t>(ch - 'a');
            else if (ch >= 'A' && ch <= 'F') v = 10U + static_cast<uint32_t>(ch - 'A');
            else throw VulException("Invalid hexadecimal literal in breakpoint: " + value);
            for (int bit = 3; bit >= 0; --bit) {
                bits.push_back(((v >> bit) & 1U) ? '1' : '0');
            }
        }
        size_t first_one = bits.find('1');
        std::string normalized = (first_one == std::string::npos) ? "0" : bits.substr(first_one);
        if (normalized.size() > width) {
            throw VulException("Breakpoint literal exceeds traced signal width");
        }
        return std::string(width - normalized.size(), '0') + normalized;
    }
    return breakpointDecimalToBits(value, width);
}

// Keep the instance separator until a reference has been validated. A dotted
// member path must not accidentally address a different module.
struct BreakTarget {
    std::string runtime_name;
    const VulTracedSignal *signal;
};
using BreakTargets = std::map<std::string, BreakTarget>;

inline BreakTargets collectBreakTargets(const VulConcreteProject &project, const VulTraceTable &table) {
    BreakTargets targets;
    std::deque<shared_ptr<VulStaticModuleInstance>> todo{project.top_module_instance};
    while (!todo.empty()) {
        const auto node = todo.front();
        todo.pop_front();
        todo.insert(todo.end(), node->children.begin(), node->children.end());
        const auto it = table.find(node->instance_id);
        if (it == table.end()) continue;
        const auto prefix = node->concatInstancePath("::") + ".";
        const auto runtime = node->concatInstancePath(".") + ".";
        for (const auto &sig : it->second)
            targets.emplace(prefix + sig.signal_path, BreakTarget{runtime + sig.signal_path, &sig});
    }
    return targets;
}

inline std::string breakpointValue(const std::string &value, const VulTracedSignal &sig) {
    if (!sig.is_signed || !value.starts_with("-")) {
        auto bits = breakpointParseLiteralToBits(value, sig.bit_width);
        if (sig.is_signed && bits.front() == '1' && value.find_first_not_of("0123456789") == std::string::npos)
            throw VulException("Decimal breakpoint literal exceeds signed range");
        return bits;
    }
    auto bits = breakpointParseLiteralToBits(value.substr(1), sig.bit_width);
    if (bits.front() == '1' && bits.find('1', 1) != std::string::npos)
        throw VulException("Negative breakpoint literal exceeds traced signal width");
    // Convert the magnitude to two's complement at the declared width.
    auto first = bits.find_last_of('1');
    if (first != std::string::npos)
        for (size_t i = 0; i < first; ++i) bits[i] = bits[i] == '1' ? '0' : '1';
    return bits;
}

inline VulBreakPointSpec parseBreakExpression(const std::string &expr, const BreakTargets &targets) {
    VulBreakPointSpec spec;
    spec.expr_text = breakpointTrimCopy(expr);
    for (const auto &raw : breakpointSplitTopLevelAndClauses(breakpointStripOneLayerParens(spec.expr_text))) {
        const auto clause = breakpointStripOneLayerParens(raw);
        const auto pos = clause.find_first_of("=!<>");
        const bool bare = pos == std::string::npos;
        auto ref = breakpointTrimCopy(clause.substr(0, pos));
        if (ref.find('*') != std::string::npos)
            throw VulException("Breakpoint signal must be an exact traced signal path, wildcard is not allowed: " + ref);
        if (bare && !ref.ends_with(".__call__")) ref += ".__call__";
        const auto it = targets.find(ref);
        if (it == targets.end())
            throw VulException("Breakpoint signal '" + ref + "' is not a traced signal. Use an exact path and add a matching --trace rule first.");
        const auto &sig = *it->second.signal;
        const auto op = bare ? "==" : clause.substr(pos, clause[pos+1] == '=' ? 2 : 1);
        if (op != "==" && op != "!=" && op != "<" && op != ">" && op != "<=" && op != ">=")
            throw VulException("Invalid breakpoint comparison in: " + clause);
        const auto value = bare ? "1" : breakpointTrimCopy(clause.substr(pos + op.size()));
        if (bare && sig.kind != TraceKind::Call) throw VulException("Expected transaction call: " + ref);
        const bool require_sample = sig.kind != TraceKind::Register && sig.kind != TraceKind::Call;
        spec.conditions.push_back({ref, it->second.runtime_name, breakpointValue(value, sig), value,
                                   op, sig.is_signed, require_sample});
    }
    return spec;
}

inline std::vector<VulBreakPointSpec> parseBreakSpecs(
    const std::string &break_file,
    const std::string &break_line,
    const BreakTargets &targets
) {
    std::vector<VulBreakPointSpec> specs;
    if (!break_file.empty()) {
        std::filesystem::path break_path(break_file);
        if (!std::filesystem::exists(break_path) || !std::filesystem::is_regular_file(break_path)) {
            throw VulException("Breakpoint description file does not exist: " + break_file);
        }
        std::ifstream break_file_stream(break_path.string());
        if (!break_file_stream.is_open()) {
            throw VulException("Failed to open breakpoint description file: " + break_file);
        }
        std::string line;
        while (std::getline(break_file_stream, line)) {
            uint64_t commentpos = 0;
            if ((commentpos = line.find('#')) != string::npos) {
                line = line.substr(0, commentpos);
            }
            if ((commentpos = line.find("//")) != string::npos) {
                line = line.substr(0, commentpos);
            }
            line = breakpointTrimCopy(line);
            if (line.empty()) continue;
            specs.push_back(parseBreakExpression(line, targets));
        }
    }
    if (!break_line.empty()) {
        specs.push_back(parseBreakExpression(break_line, targets));
    }
    return specs;
}
