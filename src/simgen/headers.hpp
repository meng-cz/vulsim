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

struct VulStaticTestHarnessModule;

namespace simgen {

string genCurrentTimeString();

bool usesTestApi(const VulStaticTestHarnessModule &test);
void appendTestApi(vector<string> &out, const VulStaticBundleLib &bundles);

vector<string> genStaticBundle(const VulStaticBundle &bundle);

vector<string> genStaticConfigHeaderCode(const VulStaticConfigLib &configlib);

vector<string> genStaticBundleHeaderCode(const VulStaticBundleLib &bundlelib);

vector<string> genStaticGlobalHelperHeaderCode(const vector<string> &helper_codes);

vector<string> genStaticProjectHeaderCode(
    const VulStaticConfigLib &configlib,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &helper_codes
);

namespace detail {
inline const string CodeTab = "    ";
vector<string> genHeaderPrelude();
string _genStaticMemberTypeStr(const VulStaticBundleMember &member);
vector<string> _genStaticBundle(const VulStaticBundle &bundle);
} // namespace detail

} // namespace simgen
