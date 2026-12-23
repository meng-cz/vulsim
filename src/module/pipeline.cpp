// Copyright (c) 2026 Meng Chengzhen, in Shandong University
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

#include "detail.hpp"
#include "apiinline/utils.hpp"
#include "call_analysis.hpp"
#include "port_shape.h"
#include <regex>
#include <set>

namespace vulmodule::detail {
namespace {
using apiinline::TokenInfo;

// Recognize lambda bodies by their capture list and optional declarator.
// Skip balanced groups in the declarator, e.g. noexcept(...) and parameters.
int lambdaBody(const vector<TokenInfo> &tokens, int start) {
    using apiinline::findMatching;
    const int size = static_cast<int>(tokens.size());
    if (start && (tokens[start-1].kind == CXToken_Identifier ||
                  tokens[start-1].spelling == "]" || tokens[start-1].spelling == ")")) return -1;
    int close = findMatching(tokens, start, "[", "]");
    if (close < 0 || close + 1 >= size) return -1;
    const auto &next = tokens[close+1].spelling;
    if (next != "{" && next != "(" && next != "<" && next != "mutable" && next != "constexpr" &&
        next != "consteval" && next != "noexcept" && next != "->") return -1;
    for (int i = close + 1; i < size; ++i) {
        const auto &t = tokens[i].spelling;
        if (t == "{") return i;
        if (t == ";" || t == "}") break;
        if (t == "(") {
            i = findMatching(tokens, i, "(", ")");
            if (i < 0) break;
        }
    }
    return -1;
}

// Let Clang resolve local constexpr names in their actual lexical scope.
// The first child of an if without an initializer is its condition. An
// unresolved expression is left to the existing CONFIG expression evaluator.
using Conditions = std::map<unsigned, bool>;
CXChildVisitResult collectConditions(CXCursor cursor, CXCursor, CXClientData data) {
    if (clang_getCursorKind(cursor) == CXCursor_IfStmt) {
        clang_visitChildren(cursor, [](CXCursor child, CXCursor parent, CXClientData data) {
            if (!clang_isExpression(clang_getCursorKind(child))) return CXChildVisit_Break;
            if (auto value = clang_Cursor_Evaluate(child)) {
                if (clang_EvalResult_getKind(value) == CXEval_Int) {
                    unsigned start = 0;
                    clang_getFileLocation(clang_getCursorLocation(parent), nullptr, nullptr, nullptr, &start);
                    static_cast<Conditions *>(data)->emplace(start, clang_EvalResult_getAsLongLong(value) != 0);
                }
                clang_EvalResult_dispose(value);
            }
            return CXChildVisit_Break;
        }, data);
    }
    return CXChildVisit_Recurse;
}

vector<TokenInfo> pipelineTokens(string &analysis, const VulStaticConfigLib &config) {
    using namespace apiinline;
    string prefix;
    Conditions conditions;
    const bool evaluate = analysis.find("constexpr") != string::npos;
    if (evaluate) {
        for (int bits : {8, 16, 32, 64}) {
            string width = std::to_string(bits);
            prefix += "using uint" + width + "_t = __UINT" + width + "_TYPE__;\n";
            prefix += "using int" + width + "_t = __INT" + width + "_TYPE__;\n";
        }
        for (const auto &[key, value] : config)
            prefix += "constexpr int64_t " + key + " = " + std::to_string(value) + ";\n";
        prefix += "void __vul_pipeline_body() {\n";
    }
    auto tokens = evaluate ? tokenizeWithLibclang(prefix + analysis + "\n}", collectConditions, &conditions)
                           : tokenizeWithLibclang(analysis);
    std::erase_if(tokens, [&](const TokenInfo &t) {
        return t.kind == CXToken_Comment || t.start < prefix.size() || t.start >= prefix.size() + analysis.size();
    });
    for (auto &t : tokens) {
        t.start -= prefix.size();
        t.end -= prefix.size();
    }
    for (int i = 0; i + 2 < static_cast<int>(tokens.size()); ++i) {
        if (tokens[i].spelling != "if" || tokens[i+1].spelling != "constexpr") continue;
        auto condition = conditions.find(prefix.size() + tokens[i].start);
        if (condition == conditions.end()) continue;
        int end = findMatching(tokens, i+2, "(", ")");
        if (end < 0) continue;
        // Only edit the analysis copy and keep every source offset stable.
        const auto begin = tokens[i+2].end;
        std::fill(analysis.begin() + begin, analysis.begin() + tokens[end].start, ' ');
        analysis[begin] = condition->second ? '1' : '0';
    }
    return tokens;
}

void analyzeBody(const VulStaticModuleInstance &mod, VulStaticPipeline &pipe) {
    using namespace apiinline;
    if (mod.requests.empty()) return;
    for (auto &line : pipe.codelines) if (!line.ends_with('\n')) line += '\n';
    const string code = joinLines(pipe.codelines);
    auto analysis = code;
    const auto tokens = pipelineTokens(analysis, mod.connection_config);
    // activeConstexprCode masks discarded branches without moving offsets.
    // Retain their syntax for C++ name lookup, but allocate no hardware slots.
    const auto active = pipe.requests.empty() ? code : activeConstexprCode(std::move(analysis), mod.connection_config);
    std::set<ServiceEndpoint> used;
    int nested_end = -1;
    size_t line = 0, previous = 0;
    for (int i = 0; i < int(tokens.size()); ++i) {
        const auto &token = tokens[i];
        if (i > nested_end && token.spelling == "[") {
            const int body = lambdaBody(tokens, i);
            if (body >= 0) nested_end = findMatching(tokens, body, "{", "}");
        }
        if (token.spelling == "return" && i > nested_end && i+1 < int(tokens.size()) &&
            tokens[i+1].spelling == ";") pipe.returns.push_back(token.start);
        if (token.kind != CXToken_Identifier || !mod.requests.contains(token.spelling)) continue;
        if (i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "->" ||
                  tokens[i-1].spelling == "::")) continue;
        VulPipelineCall call;
        int open = -1, close = -1;
        if (!parseRequestCall(code, tokens, i, call.coordinates, open, close)) continue;
        call.name = token.spelling;
        call.begin = token.start;
        call.args_begin = tokens[open].end;
        call.end = tokens[close].end;
        line += std::count(code.begin() + previous, code.begin() + call.begin, '\n');
        previous = call.begin;
        call.location = line < pipe.codelines_debug.size() ? pipe.codelines_debug[line] : pipe.declaration_loc;
        VulErrorContextGuard guard(call.location.file + ":" + std::to_string(call.location.line));
        if (!pipe.requests.contains(call.name))
            throw VulException("Undeclared PIPELINE REQUEST: " + pipe.name + "." + call.name);
        if (i <= nested_end)
            throw VulException("PIPELINE REQUEST must be called outside a nested lambda: " + call.name);
        if (active[call.begin] != ' ') {
            call.slots = portCallSlots(mod.requests.at(call.name).port_dims, call.coordinates, mod.connection_config);
            for (auto slot : call.slots)
                if (!used.emplace(call.name, slot).second)
                    throw VulException("Repeated call to PIPELINE REQUEST " + call.name +
                                       "[" + std::to_string(slot) + "]");
        }
        pipe.calls.push_back(std::move(call));
    }
    std::sort(pipe.calls.begin(), pipe.calls.end(), [](const auto &a, const auto &b) {
        return a.end < b.end;
    });
}
} // namespace

// A staged port has a single driver, including when generating hardware
// without TestMain (and hence without a simulation update graph).
void analyzePipelines(VulStaticModuleInstance &mod) {
    if (mod.pipelines.empty()) return;
    auto calls = [](const vector<string> &lines, const string &name) {
        if (lines.empty()) return false;
        const auto code = joinCode(lines);
        // Explicit access to this module uses the same reserved port. Ignore
        // unrelated objects and namespaces that happen to use the same name.
        static const std::regex self(R"((\bthis\s*->|\(\s*\*\s*this\s*\)\s*\.)\s*$)");
        for (const auto &[pos, index] : TransactionText(code).indices(name)) {
            const auto prev = pos ? code.find_last_not_of(" \r\n\t", pos - 1) : string::npos;
            if (prev == string::npos) return true;
            if (prev && code.compare(prev - 1, 2, "::") == 0) continue;
            if (code[prev] == '.' || (prev && code.compare(prev - 1, 2, "->") == 0)) {
                if (std::regex_search(code.begin(), code.begin() + pos, self)) return true;
                continue;
            }
            return true;
        }
        return false;
    };
    for (auto &pipe : mod.pipelines) {
        VulErrorContextGuard guard("Analyzing PIPELINE " + pipe.name);
        analyzeBody(mod, pipe);
        for (const auto &[name, stage] : pipe.requests) {
            auto check = [&](const vector<string> &lines) {
                if (calls(lines, name)) throw VulException("REQUEST reserved by PIPELINE " + pipe.name + ": " + name);
            };
            check(mod.helper_codes);
            for (const auto &reg : mod.registers) check(reg.reset_codelines);
            for (const auto &wire : mod.wires) check(wire.reset_codelines);
            for (const auto &tick : mod.tick_blocks) check(tick.codelines);
            for (const auto &[_, logic] : mod.serv_logic_blocks) {
                check(logic.codelines);
                check(logic.cond_codelines);
            }
            for (const auto &[_, logic] : mod.query_logic_blocks) check(logic.codelines);
            for (const auto &conn : mod.req_connections)
                if (conn.serv_instance.empty() && conn.serv_name == name)
                    throw VulException("Cannot forward to PIPELINE REQUEST: " + name);
        }
    }
}
} // namespace vulmodule::detail
