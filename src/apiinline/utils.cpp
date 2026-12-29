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

#include "apiinline/utils.hpp"

#include <clang/Basic/IdentifierTable.h>
#include <clang/Lex/Lexer.h>
#include <clang/Lex/LiteralSupport.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <string_view>
#include <unordered_set>

namespace apiinline {

namespace {

struct ClangString {
    CXString value;
    ~ClangString() { clang_disposeString(value); }
    string str() const { return clang_getCString(value); }
};

// clang_tokenize normalizes identifier spellings but reports byte offsets
// in the original file, including any line splices or universal characters.
string identifierSpelling(const clang::Token &token, const clang::LangOptions &options) {
    const auto raw = token.getRawIdentifier();
    string spelling;
    if (token.needsCleaning()) {
        for (auto p = raw.begin(); p < raw.end();) {
            const auto c = clang::Lexer::getCharAndSizeNoWarn(p, options);
            spelling += c.Char;
            p += c.Size;
        }
    } else {
        spelling.assign(raw.data(), raw.size());
    }
    if (token.hasUCN()) {
        llvm::SmallString<64> expanded;
        clang::expandUCNs(expanded, spelling);
        spelling.assign(expanded.begin(), expanded.end());
    }
    return spelling;
}

vector<TokenInfo> lexTokens(const string &code) {
    static const auto options = [] {
        clang::LangOptions opts;
        vector<string> includes;
        clang::LangOptions::setLangDefaults(opts, clang::Language::CXX,
            llvm::Triple(llvm::sys::getDefaultTargetTriple()), includes, clang::LangStandard::lang_cxx20);
        // These driver options are separate from the language standard.
        opts.GNUKeywords = false;
        opts.CXXOperatorNames = true;
        opts.Char8 = true;
        return opts;
    }();
    // Only look up predefined keywords. Never intern user names across jobs.
    static const clang::IdentifierTable keywords(options);
    clang::Lexer lexer({}, options, code.data(), code.data(), code.data() + code.size());
    lexer.SetCommentRetentionState(true);
    vector<TokenInfo> out;
    clang::Token token;
    while (true) {
        lexer.LexFromRawLexer(token);
        if (token.is(clang::tok::eof)) break;
        const unsigned end = lexer.getCurrentBufferOffset();
        const unsigned start = end - token.getLength();
        if (token.is(clang::tok::raw_identifier)) {
            auto spelling = identifierSpelling(token, options);
            const auto found = keywords.find(spelling);
            const bool keyword = found != keywords.end() && found->second->getTokenID() != clang::tok::identifier;
            out.push_back({std::move(spelling), keyword ? CXToken_Keyword : CXToken_Identifier, start, end});
        } else {
            const auto kind = token.isLiteral() ? CXToken_Literal :
                              token.is(clang::tok::comment) ? CXToken_Comment : CXToken_Punctuation;
            out.push_back({code.substr(start, token.getLength()), kind, start, end});
        }
    }
    return out;
}

} // namespace

string joinLines(const vector<string> &lines) {
    string out;
    for (const auto &line : lines) {
        out += line;
    }
    return out;
}

vector<string> splitLinesKeepEnds(const string &code) {
    vector<string> lines;
    size_t pos = 0;
    while (pos < code.size()) {
        size_t next = code.find('\n', pos);
        if (next == string::npos) {
            lines.push_back(code.substr(pos));
            return lines;
        }
        lines.push_back(code.substr(pos, next - pos + 1));
        pos = next + 1;
    }
    return lines;
}

int findMatching(
    TokenRange tokens,
    int open_idx,
    const string &open_spelling,
    const string &close_spelling
) {
    int depth = 0;
    for (int i = open_idx; i < static_cast<int>(tokens.size()); ++i) {
        if (tokens[i].spelling == open_spelling) {
            ++depth;
        } else if (tokens[i].spelling == close_spelling) {
            --depth;
            if (depth == 0) {
                return i;
            }
        }
    }
    return -1;
}

string sourceBetween(const string &code, const TokenInfo &first, const TokenInfo &last) {
    if (last.end <= first.start) {
        return "";
    }
    return code.substr(first.start, last.end - first.start);
}

vector<TokenRange> splitTopLevelArgRanges(TokenRange tokens, int first_idx, int last_idx) {
    vector<TokenRange> args;
    if (first_idx > last_idx) {
        return args;
    }
    int start_idx = first_idx;
    int paren_depth = 0;
    int bracket_depth = 0;
    int brace_depth = 0;
    int angle_depth = 0;
    for (int i = first_idx; i <= last_idx; ++i) {
        const string &s = tokens[i].spelling;
        if (s == "(") ++paren_depth;
        else if (s == ")") --paren_depth;
        else if (s == "[") ++bracket_depth;
        else if (s == "]") --bracket_depth;
        else if (s == "{") ++brace_depth;
        else if (s == "}") --brace_depth;
        else if (s == "<") ++angle_depth;
        else if (s == ">") --angle_depth;
        else if (s == "," && paren_depth == 0 && bracket_depth == 0 && brace_depth == 0 && angle_depth == 0) {
            args.push_back(tokens.subspan(start_idx, i - start_idx));
            start_idx = i + 1;
        }
    }
    args.push_back(tokens.subspan(start_idx, last_idx + 1 - start_idx));
    return args;
}

vector<string> splitTopLevelArgs(
    const string &code,
    const vector<TokenInfo> &tokens,
    int first_idx,
    int last_idx
) {
    vector<string> args;
    for (auto arg : splitTopLevelArgRanges(tokens, first_idx, last_idx))
        args.push_back(arg.empty() ? string{} : sourceBetween(code, arg.front(), arg.back()));
    return args;
}

bool overlapsExisting(const vector<Replacement> &repls, uint32_t start, uint32_t end) {
    for (const auto &repl : repls) {
        if (start < repl.end && repl.start < end) {
            return true;
        }
    }
    return false;
}

vector<TokenInfo> tokenizeWithLibclang(const string &code, CXCursorVisitor visitor, CXClientData data) {
    if (!visitor) return lexTokens(code);

    const char *args[] = {
        "-std=c++20",
        "-xc++",
        "-I.",
        "-I/usr/lib/llvm-14/include"
    };
    const string filename = "vulsim_apiinline.cpp";
    CXUnsavedFile unsaved;
    unsaved.Filename = filename.c_str();
    unsaved.Contents = code.c_str();
    unsaved.Length = code.size();

    CXIndex index = clang_createIndex(0, 0);
    CXTranslationUnit tu = clang_parseTranslationUnit(
        index,
        filename.c_str(),
        args,
        sizeof(args) / sizeof(args[0]),
        &unsaved,
        1,
        CXTranslationUnit_KeepGoing
    );
    vector<TokenInfo> out;
    if (tu == nullptr) {
        clang_disposeIndex(index);
        return out;
    }

    clang_visitChildren(clang_getTranslationUnitCursor(tu), visitor, data);
    CXFile file = clang_getFile(tu, filename.c_str());
    CXSourceLocation start = clang_getLocationForOffset(tu, file, 0);
    CXSourceLocation end = clang_getLocationForOffset(tu, file, static_cast<unsigned>(code.size()));
    CXSourceRange range = clang_getRange(start, end);
    CXToken *tokens = nullptr;
    unsigned num_tokens = 0;
    clang_tokenize(tu, range, &tokens, &num_tokens);
    out.reserve(num_tokens);
    for (unsigned i = 0; i < num_tokens; ++i) {
        CXSourceRange extent = clang_getTokenExtent(tu, tokens[i]);
        CXSourceLocation loc_start = clang_getRangeStart(extent);
        CXSourceLocation loc_end = clang_getRangeEnd(extent);
        unsigned start_offset = 0;
        unsigned end_offset = 0;
        clang_getFileLocation(loc_start, nullptr, nullptr, nullptr, &start_offset);
        clang_getFileLocation(loc_end, nullptr, nullptr, nullptr, &end_offset);
        ClangString spelling{clang_getTokenSpelling(tu, tokens[i])};
        out.push_back(TokenInfo{
            spelling.str(),
            clang_getTokenKind(tokens[i]),
            start_offset,
            end_offset
        });
    }
    clang_disposeTokens(tu, tokens, num_tokens);
    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);
    return out;
}

// Avoid joining identical bytes again, even if line boundaries have moved.
static bool sameSource(std::string_view cached, const vector<string> &lines) {
    for (const auto &line : lines) {
        if (!cached.starts_with(line)) return false;
        cached.remove_prefix(line.size());
    }
    return cached.empty();
}

const InlineTokenCache::Snapshot &InlineTokenCache::get(const vector<string> &lines) {
    if (sameSource(current.code, lines)) return current;
    auto code = joinLines(lines);
    current.tokens = lexTokens(code);
    current.code = std::move(code);
    return current;
}

string applyReplacements(string code, vector<Replacement> repls) {
    std::sort(repls.begin(), repls.end(), [](const Replacement &a, const Replacement &b) {
        return a.start > b.start;
    });
    for (const auto &repl : repls) {
        code.replace(repl.start, repl.end - repl.start, repl.text);
    }
    return code;
}

InlineCode applyReplacementsWithDebug(
    const vector<string> &lines,
    const VulDebugLocs &debug,
    vector<Replacement> repls
) {
    const string code = joinLines(lines);
    vector<uint32_t> line_start_offsets;
    line_start_offsets.reserve(lines.size());
    uint32_t offset = 0;
    for (const auto &line : lines) {
        line_start_offsets.push_back(offset);
        offset += static_cast<uint32_t>(line.size());
    }

    auto loc_for_offset = [&](uint32_t pos) -> VulDebugLoc {
        if (line_start_offsets.empty()) {
            return {};
        }
        auto it = std::upper_bound(line_start_offsets.begin(), line_start_offsets.end(), pos);
        size_t idx = (it == line_start_offsets.begin()) ? 0 : static_cast<size_t>((it - line_start_offsets.begin()) - 1);
        if (idx < debug.size()) {
            return debug[idx];
        }
        return {};
    };

    // Multiple helpers can be inserted at the same offset. Preserve their
    // declaration order and store one origin per line, not per character.
    std::stable_sort(repls.begin(), repls.end(), [](const Replacement &a, const Replacement &b) {
        return a.start < b.start;
    });
    InlineCode out;
    auto append = [&](std::string_view text, const VulDebugLoc &loc) {
        while (!text.empty()) {
            if (out.lines.empty() || out.lines.back().ends_with('\n')) {
                out.lines.emplace_back();
                out.debug.push_back(loc);
            } else if (!out.debug.back().valid()) {
                out.debug.back() = loc;
            }
            auto end = text.find('\n');
            const auto size = end == string::npos ? text.size() : end + 1;
            out.lines.back().append(text.substr(0, size));
            text.remove_prefix(size);
        }
    };
    uint32_t cursor = 0;
    auto copy_until = [&](size_t end) {
        while (cursor < end) {
            auto next = code.find('\n', cursor);
            auto stop = next == string::npos ? end : std::min(end, next + 1);
            append(std::string_view(code).substr(cursor, stop - cursor), loc_for_offset(cursor));
            cursor = stop;
        }
    };
    for (const auto &repl : repls) {
        copy_until(repl.start);
        append(repl.text, repl.origin.valid() ? repl.origin : loc_for_offset(repl.start));
        cursor = repl.end;
    }
    copy_until(code.size());
    return out;
}

bool parseRequestCall(
    const string &code,
    const vector<TokenInfo> &tokens,
    int name_idx,
    string &idx_expr,
    int &open_idx,
    int &close_idx
) {
    int cursor = name_idx + 1;
    idx_expr.clear();
    if (cursor < static_cast<int>(tokens.size()) && tokens[cursor].spelling == "<") {
        // A comparison inside a parenthesized non-type argument is not the closing angle.
        int close_angle = -1;
        int parentheses = 0;
        int brackets = 0;
        for (int i = cursor + 1; i < static_cast<int>(tokens.size()); ++i) {
            const auto &token = tokens[i].spelling;
            if (token == "(") ++parentheses;
            else if (token == ")") --parentheses;
            else if (token == "[") ++brackets;
            else if (token == "]") --brackets;
            else if (token == ">" && parentheses == 0 && brackets == 0) { close_angle = i; break; }
        }
        if (close_angle < 0) {
            return false;
        }
        if (cursor + 1 <= close_angle - 1) {
            idx_expr = sourceBetween(code, tokens[cursor + 1], tokens[close_angle - 1]);
        }
        if (idx_expr.empty()) idx_expr = " ";
        cursor = close_angle + 1;
    }
    if (cursor >= static_cast<int>(tokens.size()) || tokens[cursor].spelling != "(") {
        return false;
    }
    open_idx = cursor;
    close_idx = findMatching(tokens, cursor, "(", ")");
    return close_idx >= 0;
}

} // namespace apiinline
