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
#include "module/resources.hpp"
#include "apiinline/render.hpp"

struct VulStaticModuleInstance;

namespace apiinline {

string keyHashHelper(const VulStaticKeyed &table, const string &fn);
string mapHelpers(const VulStaticMap &m, const VulStaticBundleLib &lib, const string &fn);
string priorityQueueHelpers(const VulStaticPriorityQueue &q, const VulStaticBundleLib &lib, const string &fn);
string idPoolHelpers(const VulStaticIDPool &pool, const string &fn);
string linkedListHelpers(const VulStaticLinkedList &list, const VulStaticBundleLib &lib, const string &fn);

vector<string> inlineAPIs(
    const VulStaticModuleInstance &module,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &logic_hls_codes
);

InlineCode inlineAPIs(
    const VulStaticModuleInstance &module,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &logic_hls_codes,
    const VulDebugLocs &logic_hls_debug
);

} // namespace apiinline
