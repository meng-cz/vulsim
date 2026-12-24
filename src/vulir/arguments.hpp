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

#include <optional>
#include <utility>
#include <vector>

using std::vector;
using std::pair;

std::optional<pair<string, string>> parseKeyValueArg(const string &raw_arg);
vector<string> splitTopLevelCsv(const string &raw);
// An axis cannot absorb a neighboring dimension or selector.
bool hasSingleAxisSyntax(const string &text);
void appendDimList(vector<string> &dims, const string &raw_value);
bool parseBoolAttribute(const string &key, const string &value);
void ensureAttrValue(const string &macro_name, const string &key, const string &value);
bool isAttrKey(const std::optional<pair<string, string>> &attr, const string &key);
std::optional<string> parseCoordinateBindingValue(const string &raw_value);
