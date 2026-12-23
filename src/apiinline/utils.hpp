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

#include "bundlelib.h"
#include "module/common.hpp"

#include <clang-c/Index.h>
#include <span>

namespace apiinline {

struct TokenInfo {
    string spelling;
    CXTokenKind kind;
    uint32_t start = 0;
    uint32_t end = 0;
};

using TokenRange = std::span<const TokenInfo>;

// One inlining run owns the latest source and all of its token spellings.
// Views remain valid until the next get() with different source text.
class InlineTokenCache {
public:
    struct Snapshot {
        string code;
        vector<TokenInfo> tokens;
    };

    const Snapshot &get(const vector<string> &lines);

private:
    Snapshot current;
};

struct Replacement {
    uint32_t start = 0;
    uint32_t end = 0;
    string text;
    VulDebugLoc origin;
};

struct InlineCode {
    vector<string> lines;
    VulDebugLocs debug;
};

string packedSlice(const string &root, const FlatField &field);
string packPort(const string &port, unsigned width, const vector<FlatField> &fields, const string &index = "P");

string joinLines(const vector<string> &lines);

vector<string> splitLinesKeepEnds(const string &code);

string uintExtractExpr(const string &var, uint32_t high, uint32_t low);

string castToLvalueTypeExpr(const string &lvalue_expr, const string &value_expr);

string packFlatFieldValueExpr(const string &value_expr, const FlatField &field);

string unpackFlatFieldValueExpr(
    const string &lvalue_expr,
    const string &value_expr,
    const FlatField &field
);

string flatFieldValueExpr(const string &root, const string &flat_name);

string enumDefaultValueExpr(
    const VulStaticTypeSignature &type,
    const VulStaticBundleLib &bundlelib
);

string defaultValueExprForType(
    const VulStaticTypeSignature &type,
    const VulStaticBundleLib &bundlelib
);

int findMatching(
    TokenRange tokens,
    int open_idx,
    const string &open_spelling,
    const string &close_spelling
);

string sourceBetween(const string &code, const TokenInfo &first, const TokenInfo &last);

vector<TokenRange> splitTopLevelArgRanges(TokenRange tokens, int first_idx, int last_idx);

vector<string> splitTopLevelArgs(
    const string &code,
    const vector<TokenInfo> &tokens,
    int first_idx,
    int last_idx
);

bool overlapsExisting(const vector<Replacement> &repls, uint32_t start, uint32_t end);

// Raw C++20 lexing unless an AST visitor explicitly needs a translation unit.
vector<TokenInfo> tokenizeWithLibclang(const string &code, CXCursorVisitor visitor = nullptr,
                                      CXClientData data = nullptr);

string applyReplacements(string code, vector<Replacement> repls);

size_t findLogicSubmoduleFunctionStart(const string &code);

size_t findLogicSubmoduleBodyInsertion(const string &code);

InlineCode applyReplacementsWithDebug(
    const vector<string> &lines,
    const VulDebugLocs &debug,
    vector<Replacement> repls
);

InlineCode normalizeTemplateLambdaCalls(
    const vector<string> &lines,
    const VulDebugLocs &debug,
    InlineTokenCache *cache = nullptr
);

bool parseRequestCall(const string &code, const vector<TokenInfo> &tokens, int name_idx,
                      string &idx_expr, int &open_idx, int &close_idx);

} // namespace apiinline
