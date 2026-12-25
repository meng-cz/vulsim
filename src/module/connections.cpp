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

#include "vulir/location_error.hpp"
#include "detail.hpp"
#include "configexpr.hpp"
#include "stringop.hpp"
#include "instance_graph.h"
#include "port_shape.h"
#include <cctype>
#include <optional>

namespace vulmodule::detail {
namespace {
static const VulStaticInstanceDecl &requireInstanceDecl(
    const unordered_map<InstanceName, VulStaticInstanceDecl> &instances,
    const string &name,
    const string &ctx
) {
    auto it = instances.find(name);
    if (it == instances.end()) {
        throw VulException("Instance '" + name + "' not found while " + ctx);
    }
    return it->second;
}

// Only bare loop variables introduce a binding. All arithmetic, including
// constant offsets, goes through the same expression evaluator at expansion.
static VulConnIndexExpr parseConnIndexExpr(const string &expr) {
    if (expr.empty()) throw VulException("Empty array index expression");
    VulConnIndexExpr index;
    index.expr = expr;
    if (expr == "*") {
        index.kind = VulConnIndexKind::Wildcard;
    } else if (expr == "$" || expr == "?") {
        index.kind = VulConnIndexKind::LoopVar;
        index.loop_dim = expr == "$" ? 0 : 1;
    } else if (expr.find_first_of("$?") != string::npos) {
        index.kind = VulConnIndexKind::GeneralExpr;
    }
    return index;
}

static vector<VulConnIndexExpr> parseConnIndices(const vulir::Child &parsed) {
    vector<VulConnIndexExpr> out;
    out.reserve(parsed.indices.size());
    for (const auto &expr : parsed.indices) {
        out.push_back(parseConnIndexExpr(expr));
    }
    return out;
}

} // namespace

void staticalizeConnections(InstantiationContext &ctx) {
    auto &instance = ctx.instance;
    const auto &temp = ctx.temp;
    const auto &local_config_lib = ctx.local_config_lib;
    // req-serv connections
    instance.req_connections.clear();
    for (const auto &temp_conn : temp.req_connections) {
        VulReqServConnection conn;
        conn.source = temp_conn.source;
        conn.source_loc = temp_conn.source_loc;
        conn.req_name = temp_conn.from.port;
        conn.serv_name = temp_conn.to.port;
        const auto req_expr = temp_conn.from.child.value_or(vulir::Child{});
        const auto serv_expr = temp_conn.to.child.value_or(vulir::Child{});
        const bool req_is_top = !temp_conn.from.child;
        const bool serv_is_top = !temp_conn.to.child;
        conn.req_instance = req_expr.name;
        conn.serv_instance = serv_expr.name;
        conn.req_instance_base = req_expr.name;
        conn.req_indices = vulir::withSource(conn.source,"/from/child/indices",[&] { return parseConnIndices(req_expr); });
        conn.serv_instance_base = serv_expr.name;
        conn.serv_indices = vulir::withSource(conn.source,"/to/child/indices",[&] { return parseConnIndices(serv_expr); });

        const bool boundary = req_is_top || serv_is_top;
        auto validate_child_ref = [&](const vulir::Child &ref, const vector<VulConnIndexExpr> &indices) {
            if (ref.name.empty()) return;
            const auto &decl = requireInstanceDecl(instance.instances, ref.name, "processing connection");
            if (indices.size() != decl.array_dims.size())
                throw VulException("Dimension mismatch for array instance '" + ref.name + "'");
            for (const auto &idx : indices) {
                if (!boundary && idx.kind == VulConnIndexKind::Wildcard)
                    throw VulException("Wildcard '*' is only allowed in module boundary connections");
                if (boundary && (idx.kind == VulConnIndexKind::LoopVar || idx.kind == VulConnIndexKind::GeneralExpr))
                    throw VulException("Loop variables are only allowed in internal array connection rules");
            }
        };
        vulir::withSource(conn.source, instance.instances.contains(req_expr.name) ?
                "/from/child/indices" : "/from/child/name", [&] { validate_child_ref(req_expr,conn.req_indices); });
        vulir::withSource(conn.source, instance.instances.contains(serv_expr.name) ?
                "/to/child/indices" : "/to/child/name", [&] { validate_child_ref(serv_expr,conn.serv_indices); });

        bool bound[2] = {};
        for (size_t i=0; i<conn.req_indices.size(); ++i) {
            const auto &idx=conn.req_indices[i];
            vulir::withSource(conn.source,"/from/child/indices/"+std::to_string(i),[&] {
                if (idx.kind == VulConnIndexKind::GeneralExpr)
                    throw VulException("Loop variables on source instance '" + req_expr.name +
                        "' must appear alone in one dimension, such as [$] or [?]");
                if (idx.kind != VulConnIndexKind::LoopVar) return;
                if (bound[idx.loop_dim])
                    throw VulException("Loop variable appears multiple times on source instance '" + req_expr.name + "'");
                bound[idx.loop_dim] = true;
            });
        }
        for (size_t i=0; i<conn.serv_indices.size(); ++i) {
            const auto &idx=conn.serv_indices[i];
            vulir::withSource(conn.source,"/to/child/indices/"+std::to_string(i),[&] {
                if (idx.expr.find('$') != string::npos && !bound[0])
                    throw VulException("Destination expression '" + idx.expr + "' uses '$' without a matching source-side [$]");
                if (idx.expr.find('?') != string::npos && !bound[1])
                    throw VulException("Destination expression '" + idx.expr + "' uses '?' without a matching source-side [?]");
            });
        }
        instance.req_connections.push_back(std::move(conn));
    }

    // child service uses
    auto check_child_alias_dims = [&](const string &macro, const string &alias,
                                      const vector<string> &dims, bool explicit_dims,
                                      const vector<ConfigRealValue> &shape) {
        if (!explicit_dims) return;
        vector<ConfigRealValue> declared;
        for (const auto &dim : dims) {
            auto value = calculateConstexprValue(dim, local_config_lib);
            if (value <= 0) throw VulException(macro + " dims for alias '" + alias + "' must be positive");
            declared.push_back(value);
        }
        if (declared != shape)
            throw VulException(macro + " dims for alias '" + alias + "' do not match wildcard shape");
    };

    instance.child_service_uses.clear();
    instance.child_service_shapes.clear();
    instance.child_service_signatures.clear();
    instance.child_service_ports_materialized = false;
    for (const auto &temp_use : temp.child_service_uses) {
        const auto &expr = temp_use.child;
        const auto &decl = requireInstanceDecl(instance.instances, expr.name, "processing USE_CHILD_SERVICE");
        if (expr.indices.size() != decl.array_dims.size())
            throw VulException("Array child instance requires explicit indices in USE_CHILD_SERVICE");
        vector<ConfigRealValue> shape;
        for (size_t d = 0; d < expr.indices.size(); ++d)
            if (stringop::trim(expr.indices[d]) == "*") shape.push_back(decl.array_dims[d]);
        instance.child_service_shapes[temp_use.alias_name] = shape;
        if (!temp_use.signature.fields.empty())
            instance.child_service_signatures.emplace(temp_use.alias_name,
                staticalizeReqServ(temp_use.signature, local_config_lib));
        ConfigRealValue count = 1; for (auto dim : shape) count *= dim;
        check_child_alias_dims("USE_CHILD_SERVICE", temp_use.alias_name,
                               temp_use.dims, temp_use.has_dims, shape);
        for (uint32_t i = 0; i < count; ++i) {
            const auto wild = portCoordinates(i, shape);
            vector<ConfigRealValue> coords; size_t w = 0;
            for (size_t d = 0; d < expr.indices.size(); ++d) {
                auto value = stringop::trim(expr.indices[d]) == "*" ? wild[w++] : calculateConstexprValue(expr.indices[d], local_config_lib);
                if (value < 0 || value >= decl.array_dims[d]) throw VulException("Indexed child instance out of range in USE_CHILD_SERVICE");
                coords.push_back(value);
            }
            VulStaticChildServiceUse use;
            use.alias_name = temp_use.alias_name; use.instance_name = concreteInstanceName(expr.name, coords);
            use.service_name = temp_use.service_name; use.alias_indexed = !shape.empty(); use.alias_index = i;
            instance.child_service_uses.push_back(std::move(use));
        }
    }

    // Wildcard child queries aggregate values. Their shape belongs to the
    // returned std::array, never to function template parameters.
    instance.child_query_uses.clear();
    for (const auto &temp_use : temp.child_query_uses) {
        const auto &expr = temp_use.child;
        const auto &decl = requireInstanceDecl(instance.instances, expr.name, "processing USE_CHILD_QUERY");
        if (expr.indices.size() != decl.array_dims.size())
            throw VulException("Array child instance requires explicit indices in USE_CHILD_QUERY");
        vector<ConfigRealValue> shape;
        uint64_t count = 1;
        for (size_t d = 0; d < expr.indices.size(); ++d) {
            if (stringop::trim(expr.indices[d]) == "*") {
                shape.push_back(decl.array_dims[d]);
                if (uint64_t(decl.array_dims[d]) > UINT32_MAX / count)
                    throw VulException("USE_CHILD_QUERY wildcard shape product must fit uint32_t");
                count *= decl.array_dims[d];
            }
        }
        check_child_alias_dims("USE_CHILD_QUERY", temp_use.alias_name, temp_use.dims, temp_use.has_dims, shape);
        const auto type = parseTypeSignature(temp_use.ret_type, local_config_lib);
        for (uint32_t i = 0; i < count; ++i) {
            auto wildcard = portCoordinates(i, shape);
            vector<ConfigRealValue> coordinates;
            size_t w = 0;
            for (size_t d = 0; d < expr.indices.size(); ++d) {
                const auto value = stringop::trim(expr.indices[d]) == "*" ? wildcard[w++]
                    : calculateConstexprValue(expr.indices[d], local_config_lib);
                if (value < 0 || value >= decl.array_dims[d])
                    throw VulException("Indexed child instance out of range in USE_CHILD_QUERY");
                coordinates.push_back(value);
            }
            VulStaticChildQueryUse use;
            use.alias_name = temp_use.alias_name;
            use.instance_name = concreteInstanceName(expr.name, coordinates);
            use.query_name = temp_use.query_name;
            use.ret_type = type;
            use.return_dims = shape;
            use.alias_index = i;
            instance.child_query_uses.push_back(std::move(use));
        }
    }

}

} // namespace vulmodule::detail
