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

#include "versioning.hpp"
#include "vulir/diagnostic.hpp"

#include <algorithm>

namespace vulir {
std::span<const Node> selectedBody(const Unit &unit) {
    std::span<const Node> body(unit.decls);
    if (!body.empty() && body.front().kind == "interface") body = body.subspan(1);
    if (body.empty() || body.front().kind != "use_version") return body;
    const auto &name = body.front().attrs.at("name");
    for (const auto &version : body.subspan(1))
        if (version.attrs.at("name") == name) return version.decls;
    raiseDiagnostic(failure(ErrorCode::IR_VERSION, "unknown version " + name));
}

// Both WHENs have now been evaluated. Only live implementations need
// declarations, and only live declarations can satisfy them.
void checkImplementations(const vector<Declaration> &entries, const VCPPModuleContext &context) {
    for (const auto &entry : entries) {
        const bool service = entry.name == "SERVICE" || entry.name == "SERVICE_IMPL";
        const bool query = entry.name == "QUERY" || entry.name == "QUERY_IMPL";
        if (!service && !query) continue;
        const auto &name = entry.args.at(0);
        auto matches = [&](const auto &port) { return port.name == name; };
        if (service ? std::ranges::any_of(context.temp.services, matches) :
                      std::ranges::any_of(context.temp.queries, matches)) continue;
        throw VulException(string("E_INTERFACE: ") + (service ? "SERVICE" : "QUERY") +
                           " implementation '" + name + "' has no declaration in INTERFACE at " +
                           context.getOriginalPosition(entry.pos) + " (" + entry.id + ")");
    }
}
} // namespace vulir
