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

#include "call_analysis.hpp"
#include "configexpr.hpp"
#include "cppparse/source.hpp"
#include <clang/Frontend/ASTUnit.h>
#include <clang/Tooling/Tooling.h>
#include <algorithm>
#include <cctype>
#include <optional>
#include <regex>

namespace vulmodule::detail {

namespace {
bool isIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

} // namespace

string joinCode(const vector<string> &lines) {
    string out;
    const auto stripped = cppparse::stripComments(lines);
    uint32_t line_number = 1;
    for (size_t i = 0; i < stripped.lines.size(); ++i) {
        while (line_number < stripped.mapping[i]) { out += "\n"; ++line_number; }
        out += stripped.lines[i] + "\n"; ++line_number;
    }
    return out;
}
namespace {
size_t balancedEnd(const string &text, size_t start, char open, char close) {
    int depth = 0;
    bool quoted = false; char quote = 0;
    for (size_t i = start; i < text.size(); ++i) {
        if (quoted) { if (text[i] == '\\') ++i; else if (text[i] == quote) quoted = false; continue; }
        if (text[i] == '"' || text[i] == '\'') { quoted = true; quote = text[i]; continue; }
        if (text[i] == open) ++depth;
        if (text[i] == close && --depth == 0) return i;
    }
    throw VulException("Unbalanced constexpr conditional in transaction analysis");
}
string maskQuotedText(string text) {
    // Ignore names in literal text; retain offsets for source diagnostics.
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '"' && text[i] != '\'') continue;
        const char quote = text[i]; text[i++] = ' ';
        for (; i < text.size(); ++i) {
            const char c = text[i]; text[i] = c == '\n' ? '\n' : ' ';
            if (c == '\\') { if (++i < text.size() && text[i] != '\n') text[i] = ' '; }
            else if (c == quote) break;
        }
    }
    return text;
}
} // namespace

TransactionText::TransactionText(string code) : text(maskQuotedText(std::move(code))) {}

size_t TransactionText::lineIndex(size_t offset) const {
    return std::count(text.begin(), text.begin() + offset, '\n');
}

vector<std::pair<size_t, string>> TransactionText::indices(const string &name) const {
    vector<std::pair<size_t, string>> out;
    if (name.empty()) return out;
    for (size_t start = text.find(name); start != string::npos; start = text.find(name, start + name.size())) {
        size_t position = start + name.size();
        if ((start && isIdentChar(text[start-1])) ||
            (position < text.size() && isIdentChar(text[position]))) continue;
        position = text.find_first_not_of(" \t\r\n", position);
        if (position == string::npos) continue;
        string expression;
        if (text[position] == '<') {
            const size_t begin = ++position;
            int parens = 0;
            for (; position < text.size(); ++position) {
                if (text[position] == '(') ++parens;
                else if (text[position] == ')') --parens;
                else if (text[position] == '>' && parens == 0) break;
            }
            if (position == text.size()) continue;
            expression = text.substr(begin, position - begin);
            if (expression.empty()) expression = " ";
            position = text.find_first_not_of(" \t\r\n", position + 1);
        }
        if (position < text.size() && text[position] == '(') out.push_back({start, expression});
    }
    return out;
}

namespace {
bool keywordAt(const string &text, size_t position, const string &keyword) {
    return text.compare(position, keyword.size(), keyword) == 0 &&
        (position + keyword.size() == text.size() || !isIdentChar(text[position + keyword.size()]));
}
size_t statementEnd(const string &text, size_t position) {
    position = text.find_first_not_of(" \t\r\n", position);
    if (position == string::npos) throw VulException("Missing constexpr statement body");
    if (text[position] == '{') return balancedEnd(text, position, '{', '}') + 1;
    if (keywordAt(text, position, "if")) {
        const size_t open = text.find('(', position + 2);
        if (open == string::npos) throw VulException("Invalid conditional statement");
        size_t end = statementEnd(text, balancedEnd(text, open, '(', ')') + 1);
        size_t next = text.find_first_not_of(" \t\r\n", end);
        if (next != string::npos && keywordAt(text, next, "else")) end = statementEnd(text, next + 4);
        return end;
    }
    if (keywordAt(text, position, "for") || keywordAt(text, position, "while") || keywordAt(text, position, "switch")) {
        const size_t open = text.find('(', position);
        return statementEnd(text, balancedEnd(text, open, '(', ')') + 1);
    }
    for (size_t i = position; i < text.size(); ++i) {
        if (text[i] == '(') i = balancedEnd(text, i, '(', ')');
        else if (text[i] == '{') i = balancedEnd(text, i, '{', '}');
        else if (text[i] == '[') i = balancedEnd(text, i, '[', ']');
        else if (text[i] == ';') return i + 1;
    }
    throw VulException("Unterminated constexpr statement");
}
// In an action containing local constexpr declarations the config parser
// cannot resolve shadowing, integral conversions or declaration order. Bind
// all conditions in one C++ scope, before slicing out individual branches.
// Nonconstant action statements may refer to hardware symbols which are not
// present in this TU. Only use well-formed, constant conditions from Clang.
using Conditions = std::map<size_t, bool>;
const std::regex branchPattern(R"(\bif\s+constexpr\s*\()");
Conditions localConditions(const string &text, const string &masked, const VulStaticConfigLib &config) {
    string source = "#include <cstdint>\n";
    for (const auto &[name, value] : config)
        source += "constexpr int64_t " + name + " = " + std::to_string(value) + ";\n";
    source += "void __vul_conditions() {\n";
    // An unresolved hardware call as the only statement of an unbraced
    // branch would drop the entire IfStmt from the recovery AST. Give each
    // such body its own scope, keeping a source offset map for nested tests.
    std::map<size_t, string> insertions;
    std::map<size_t, size_t> offsets;
    for (std::sregex_iterator it(masked.begin(), masked.end(), branchPattern), end; it != end; ++it) {
        size_t begin = it->position();
        size_t open = begin + it->length() - 1;
        size_t body = text.find_first_not_of(" \t\r\n", balancedEnd(text, open, '(', ')') + 1);
        insertions[begin];
        if (body != string::npos && text[body] != '{') {
            insertions[body] += "{";
            insertions[statementEnd(text, body)] += "}";
        }
    }
    size_t copied = 0;
    for (const auto &[position, added] : insertions) {
        source.append(text, copied, position - copied);
        source += added;
        offsets[source.size()] = position;
        copied = position;
    }
    source += text.substr(copied) + "\n}\n";
    clang::IgnoringDiagConsumer diagnostics;
    auto unit = clang::tooling::buildASTFromCodeWithArgs(
        source, {"-std=c++20", "-fno-spell-checking", "-ferror-limit=0", "-w"},
        "__vul_conditions.cpp", "clang++-18", std::make_shared<clang::PCHContainerOperations>(),
        clang::tooling::getClangStripDependencyFileAdjuster(), {}, &diagnostics);
    Conditions result;
    if (!unit) return result;
    auto &ast = unit->getASTContext();
    const auto &sm = ast.getSourceManager();
    const auto visit = [&](auto &self, const clang::Stmt *s) -> void {
        if (!s) return;
        if (auto *branch = llvm::dyn_cast<clang::IfStmt>(s); branch && branch->isConstexpr()) {
            const auto *test = branch->getCond();
            if (test && !test->containsErrors() && !test->isValueDependent()) {
                auto offset = offsets.find(sm.getFileOffset(branch->getIfLoc()));
                if (offset != offsets.end())
                    if (auto value = test->getIntegerConstantExpr(ast))
                        result.emplace(offset->second, !value->isZero());
            }
        }
        for (const auto *child : s->children()) self(self, child);
    };
    for (const auto *decl : ast.getTranslationUnitDecl()->decls())
        if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl); fn && fn->getNameAsString() == "__vul_conditions")
            visit(visit, fn->getBody());
    return result;
}

string selectBranches(string text, const VulStaticConfigLib &config, bool keep_scopes,
                      const Conditions *bound, size_t base) {
    const string searchable = maskQuotedText(text);
    std::smatch match;
    size_t search = 0;
    while (search < text.size()) {
        if (!std::regex_search(searchable.cbegin() + search, searchable.cend(), match, branchPattern)) break;
        const size_t begin = search + match.position();
        const size_t paren = begin + match.length() - 1;
        const size_t endparen = balancedEnd(text, paren, '(', ')');
        const size_t body = text.find_first_not_of(" \t\r\n", endparen + 1);
        const size_t body_end = statementEnd(text, body);
        size_t end = body_end;
        size_t other = end;
        size_t next = text.find_first_not_of(" \t\r\n", end);
        if (next != string::npos && keywordAt(text, next, "else")) {
            other = text.find_first_not_of(" \t\r\n", next + 4);
            end = statementEnd(text, other);
        }
        const auto condition = text.substr(paren + 1, endparen - paren - 1);
        if (bound && !bound->contains(base + begin))
            throw VulException("Cannot evaluate local if constexpr condition: " + condition);
        const bool enabled = bound ? bound->at(base + begin) : calculateConstexprValue(condition, config) != 0;
        size_t selected = enabled ? body : other;
        size_t selected_end = enabled ? body_end : end;
        if (keep_scopes) {
            // Retain the selected condition as a literal, so a return inside
            // the active branch dominates the same statements after binding.
            const auto first = text.find_first_not_of(" \t\r\n", paren+1);
            for (size_t i = first; i < endparen; ++i)
                if (text[i] != '\n') text[i] = i == first ? (enabled ? '1' : '0') : ' ';
            const auto discarded = enabled ? other : body;
            const auto discarded_end = enabled ? end : body_end;
            for (size_t i = discarded; i < discarded_end; ++i)
                if (text[i] != '\n') text[i] = i == discarded ? ';' : ' ';
            text.replace(selected, selected_end - selected,
                         selectBranches(text.substr(selected, selected_end - selected), config, true,
                                        bound, base + selected));
            search = end;
            continue;
        }
        if (selected < selected_end && text[selected] == '{') { ++selected; --selected_end; }
        string chosen = selectBranches(text.substr(selected, selected_end - selected), config, false,
                                       bound, base + selected);
        string replacement = text.substr(begin, end - begin);
        for (auto &c : replacement) if (c != '\n') c = ' ';
        replacement.replace(selected - begin, chosen.size(), chosen);
        text.replace(begin, end - begin, replacement);
        search = end;
    }
    return text;
}
} // namespace

string activeConstexprCode(string text, const VulStaticConfigLib &config, bool keep_scopes) {
    if (text.find("constexpr") == string::npos) return text;
    static const std::regex local(R"(\bconstexpr\s+[A-Za-z_])");
    const auto masked = maskQuotedText(text);
    if (!std::regex_search(masked, branchPattern)) return text;
    std::optional<Conditions> bound;
    if (std::regex_search(masked, local)) bound = localConditions(text, masked, config);
    return selectBranches(std::move(text), config, keep_scopes, bound ? &*bound : nullptr, 0);
}

} // namespace vulmodule::detail
