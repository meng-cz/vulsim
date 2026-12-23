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

#include "apiinline/apiinline.hpp"
#include "module/instance.hpp"

#include "apiinline/bram.hpp"
#include "apiinline/queue.hpp"
#include "apiinline/register.hpp"
#include "apiinline/request.hpp"

namespace apiinline {

namespace {

InlineCode inlineCollectionAPIs(const VulStaticModuleInstance &module, const VulStaticBundleLib &lib,
                                InlineCode code, InlineTokenCache &cache) {
    if (module.maps.empty() && module.linked_lists.empty() &&
        module.priority_queues.empty() && module.id_pools.empty() && module.async_ports.empty()) return code;
    const auto &[source, tokens] = cache.get(code.lines);
    const auto start = findLogicSubmoduleFunctionStart(source);
    if (start == string::npos) return code;
    vector<Replacement> edits;
    auto rewrite = [&](const string &name, const string &prefix) {
        for (size_t i = 0; i + 3 < tokens.size(); ++i) {
            if (tokens[i].start < start || tokens[i].spelling != name ||
                tokens[i+1].spelling != ".") continue;
            if (i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "->")) continue;
            size_t method = i + 2;
            if (tokens[method].spelling == "template") ++method;
            if (method + 1 >= tokens.size() ||
                (tokens[method+1].spelling != "(" && tokens[method+1].spelling != "<")) continue;
            // Preserve the arguments, including any nested resource calls.
            edits.push_back({tokens[i].start, tokens[method].end,
                             prefix + tokens[method].spelling});
        }
    };
    for (const auto &[name, port] : module.async_ports)
        if (!port.forwarded) rewrite(name, "__vul_async_" + name + "_");
    for (const auto &q : module.priority_queues) {
        const string prefix = "__vul_pq_" + q.name + "_";
        edits.push_back({uint32_t(start), uint32_t(start), priorityQueueHelpers(q, lib, prefix), module.declaration(q.name)});
        rewrite(q.name, prefix);
    }
    for (const auto &pool : module.id_pools) {
        const string prefix = "__vul_pool_" + pool.name + "_";
        edits.push_back({uint32_t(start), uint32_t(start), idPoolHelpers(pool, prefix), module.declaration(pool.name)});
        rewrite(pool.name, prefix);
    }
    for (const auto &m : module.maps) {
        const string prefix = "__vul_map_" + m.name + "_";
        edits.push_back({uint32_t(start), uint32_t(start), mapHelpers(m, lib, prefix), module.declaration(m.name)});
        rewrite(m.name, prefix);
    }
    for (const auto &l : module.linked_lists) {
        const string prefix = "__vul_list_" + l.name + "_";
        edits.push_back({uint32_t(start), uint32_t(start), linkedListHelpers(l, lib, prefix), module.declaration(l.name)});
        rewrite(l.name, prefix);
    }
    return applyReplacementsWithDebug(code.lines, code.debug, std::move(edits));
}

} // namespace

vector<string> inlineAPIs(
    const VulStaticModuleInstance &module,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &logic_hls_codes
) {
    return inlineAPIs(module, bundlelib, logic_hls_codes, {}).lines;
}

InlineCode inlineAPIs(
    const VulStaticModuleInstance &module,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &logic_hls_codes,
    const VulDebugLocs &logic_hls_debug
) {
    InlineTokenCache cache;
    InlineCode codes = inlineRegisterAPIs(module, bundlelib, logic_hls_codes, logic_hls_debug, &cache);
    codes = inlineCollectionAPIs(module, bundlelib, std::move(codes), cache);
    codes = inlineQueueAPIs(module, bundlelib, codes.lines, codes.debug, &cache);
    codes = inlineMemoryAPIs(module, bundlelib, codes.lines, codes.debug, &cache);
    codes = inlineRequestAPIs(module, bundlelib, codes.lines, codes.debug, &cache);
    codes = normalizeTemplateLambdaCalls(codes.lines, codes.debug, &cache);
    return codes;
}

} // namespace apiinline
