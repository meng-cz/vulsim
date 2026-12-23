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

#include "configlib.h"
#include <cstddef>
#include <utility>

namespace vulmodule::detail {

string joinCode(const vector<string> &lines);
// When emitting C++ retain the conditional's scopes and an empty statement
// in place of each discarded branch. Analysis normally needs just the body.
string activeConstexprCode(string text, const VulStaticConfigLib &config, bool keep_scopes = false);

// Mask literals once for all port names while preserving diagnostic offsets.
class TransactionText {
    string text;
public:
    explicit TransactionText(string code);
    vector<std::pair<std::size_t, string>> indices(const string &name) const;
    std::size_t lineIndex(std::size_t offset) const;
};

} // namespace vulmodule::detail
