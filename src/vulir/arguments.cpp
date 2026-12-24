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

#include "arguments.hpp"

#include "../stringop.hpp"
#include <cctype>

using namespace stringop;

namespace {
bool startsQuote(const string &text, size_t i) {
    // An apostrophe in a number such as 0xFF'00 is a digit separator.
    return text[i] == '"' || (text[i] == '\'' && !(i && i + 1 < text.size() &&
        std::isalnum(static_cast<unsigned char>(text[i - 1])) &&
        std::isalnum(static_cast<unsigned char>(text[i + 1]))));
}

// Keep list splitting and axis validation consistent for nested calls and
// quoted literals. The splitter needs the commas even in unfinished edits.
bool scanCommas(const string &text, auto onComma) {
    string closing;
    char quote = 0;
    bool balanced = true;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
        } else if (startsQuote(text, i)) quote = c;
        else if (c == '(') closing += ')';
        else if (c == '[') closing += ']';
        else if (c == '{') closing += '}';
        else if (c == ')' || c == ']' || c == '}') {
            if (closing.empty() || closing.back() != c) balanced = false;
            else closing.pop_back();
        } else if (c == ',' && closing.empty()) onComma(i);
    }
    return balanced && closing.empty() && !quote;
}
} // namespace

std::optional<pair<string, string>> parseKeyValueArg(const string &raw_arg) {
    size_t split_pos = string::npos;
    int parens = 0, brackets = 0, braces = 0;
    char quote = 0;
    bool escape = false;
    for (size_t i = 0; i < raw_arg.size(); ++i) {
        const char c = raw_arg[i];
        if (quote) {
            if (escape) escape = false;
            else if (c == '\\') escape = true;
            else if (c == quote) quote = 0;
            continue;
        }
        if (startsQuote(raw_arg, i)) { quote = c; continue; }
        if (c == '(') ++parens;
        else if (c == ')') --parens;
        else if (c == '[') ++brackets;
        else if (c == ']') --brackets;
        else if (c == '{') ++braces;
        else if (c == '}') --braces;
        else if (c == '=' && !parens && !brackets && !braces &&
                 (i + 1 == raw_arg.size() || raw_arg[i+1] != '=') &&
                 (i == 0 || string("=!<>+-*/%&|^").find(raw_arg[i-1]) == string::npos)) {
            split_pos = i;
            break;
        }
    }
    if (split_pos == string::npos) return std::nullopt;
    string key = trim(raw_arg.substr(0, split_pos));
    string value = trim(raw_arg.substr(split_pos + 1));
    if (key.empty()) {
        return std::nullopt;
    }
    return pair<string, string>{std::move(key), std::move(value)};
}

vector<string> splitTopLevelCsv(const string &raw) {
    string text = trim(raw);
    if (text.size() >= 2 &&
        ((text.front() == '(' && text.back() == ')') ||
         (text.front() == '[' && text.back() == ']'))) {
        text = trim(text.substr(1, text.size() - 2));
    }

    vector<string> out;
    size_t begin = 0;
    scanCommas(text, [&](size_t i) {
        out.push_back(trim(text.substr(begin, i - begin)));
        begin = i + 1;
    });
    string last = trim(text.substr(begin));
    if (!last.empty() || !out.empty()) out.push_back(std::move(last));
    return out;
}

bool hasSingleAxisSyntax(const string &text) {
    bool single = true;
    return scanCommas(text, [&](size_t) { single = false; }) && single;
}

void appendDimList(vector<string> &dims, const string &raw_value) {
    const string value = trim(raw_value);
    if (value.size() < 2 || value.front() != '[' || value.back() != ']')
        throw VulException("dims requires a bracketed dimension list [...]");
    for (auto &dim : splitTopLevelCsv(value)) {
        dim = trim(dim);
        if (dim.empty()) {
            throw VulException("empty dimension expression");
        }
        dims.push_back(std::move(dim));
    }
}

bool parseBoolAttribute(const string &key, const string &value) {
    const string v = trim(value);
    if (v == "1" || v == "true") return true;
    if (v == "0" || v == "false") return false;
    throw VulException("attribute '" + key + "' expects 0/1 or true/false, got '" + value + "'");
}

void ensureAttrValue(const string &macro_name, const string &key, const string &value) {
    if (trim(value).empty()) {
        throw VulException(macro_name + " attribute '" + key + "' cannot be empty");
    }
}

bool isAttrKey(const std::optional<pair<string, string>> &attr, const string &key) {
    return attr && attr->first == key;
}

std::optional<string> parseCoordinateBindingValue(const string &raw_value) {
    const string value = trim(raw_value);
    if (!value.starts_with("COORD")) return std::nullopt;
    const size_t open = value.find_first_not_of(" \t\r\n", 5);
    if (open == string::npos || value[open] != '(') return std::nullopt;
    int depth = 0;
    size_t close = string::npos;
    for (size_t i = open; i < value.size(); ++i) {
        if (value[i] == '(') ++depth;
        else if (value[i] == ')' && --depth == 0) { close = i; break; }
    }
    if (close != value.size() - 1)
        throw VulException("coordinate binding expects PARAM(name)=COORD(dim), without trailing expressions");
    const string dimension = trim(value.substr(open + 1, close - open - 1));
    if (dimension.empty()) throw VulException("COORD dimension cannot be empty");
    if (splitTopLevelCsv(dimension).size() != 1)
        throw VulException("COORD requires exactly one dimension expression");
    return dimension;
}
