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

#include "emission/names.hpp"
#include "detail.hpp"
#include "emission/ports.hpp"
#include <algorithm>

namespace simgen::detail {

string wrapperName(const VulStaticModuleInstance &node, const string &port) {
    return "__wrapper_" + (node.inArray() ? emission::concreteClassName(node) : node.instance_path.back()) + "_" + port;
}

namespace {

// A call site is shared by all targets with the same storage and method.
// A compile-time transaction port (IDX) remains part of the method identity.
struct Target {
    string array;
    size_t slot = 0;
    string method;
};

Target childTarget(const ModuleGenContext &ctx, const string &name, const string &method) {
    const auto slot = ctx.children.slots.at(name);
    const auto &group = ctx.children.groups[slot.group];
    if (group.indexed()) return {group.field, slot.index, method};
    return {"", 0, group.field + "->" + method};
}

string withIndex(const string &arg) {
    return "size_t __vul_index" + (arg.empty() ? "" : ", " + arg);
}

// Ordinary neighbors have a fixed offset. Keep the hot path free of
// lookup tables even when the last row or column terminates at parent ports.
bool emitNeighborDispatch(vector<string> &out, const vector<Target> &targets, const string &args) {
    const Target *neighbor = nullptr;
    int64_t offset = 0;
    std::set<string> methods;
    vector<size_t> edges;
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto &t = targets[i];
        if (t.array.empty()) {
            if (t.method.empty() || !methods.insert(t.method).second) return false;
            edges.push_back(i);
            continue;
        }
        const int64_t delta = int64_t(t.slot) - int64_t(i);
        if (neighbor && (t.array != neighbor->array || t.method != neighbor->method || delta != offset))
            return false;
        neighbor = &t;
        offset = delta;
    }
    if (!neighbor || edges.empty()) return false;
    string index = "__vul_index";
    if (offset > 0) index += " + " + std::to_string(offset);
    if (offset < 0) index += " - " + std::to_string(-offset);
    // A column boundary would otherwise compile to a sparse jump table
    // covering the entire mesh. Test the column before dispatching its port.
    string guard;
    if (edges.size() > 1) {
        const size_t step = edges[1] - edges[0];
        if (step > 1 && edges[0] < step && edges.back() + step >= targets.size() &&
            std::all_of(edges.begin(), edges.end(), [&](size_t i) { return i % step == edges[0]; }) &&
            edges.back() == edges[0] + step * (edges.size() - 1)) {
            guard = "__vul_index % " + std::to_string(step) + " == " + std::to_string(edges[0]);
        }
    }
    if (!guard.empty()) out.push_back("if (" + guard + ") {\n");
    out.push_back("switch (__vul_index) {\n");
    for (auto slot : edges)
        out.push_back(CodeTab + "case " + std::to_string(slot) + ": return " + targets[slot].method + "(" + args + ");\n");
    out.push_back("}\n");
    if (!guard.empty()) out.push_back("}\n");
    out.push_back("return " + neighbor->array + "[" + index + "]." + neighbor->method + "(" + args + ");\n");
    return true;
}

void emitDispatch(vector<string> &out, const vector<Target> &targets, const string &args) {
    if (emitNeighborDispatch(out, targets, args)) return;
    std::map<std::pair<string, string>, size_t> cases;
    vector<size_t> routes, slots;
    for (const auto &t : targets) {
        auto [it, inserted] = cases.emplace(std::make_pair(t.array, t.method), cases.size());
        routes.push_back(it->second);
        slots.push_back(t.slot);
    }
    const string slot = indexExpression(out, slots, "__vul_index", "__vul_targets");
    if (cases.size() > 1) {
        const string route = indexExpression(out, routes, "__vul_index", "__vul_routes");
        out.push_back("switch (" + route + ") {\n");
    }
    for (const auto &[dest, id] : cases) {
        const auto &[array, method] = dest;
        const string object = array.empty() ? "" : array + "[" + slot + "].";
        const string label = cases.size() > 1 ? "case " + std::to_string(id) + ": " : "";
        const string call = method.empty() ? "" : " " + object + method + "(" + args + ")";
        out.push_back(CodeTab + label + "return" + call + ";\n");
    }
    if (cases.size() > 1)
        out.push_back("default: throw std::out_of_range(\"Invalid transaction route\");\n}\n");
}

// A void request without responses can broadcast. Keep the original order
// for each source, including boundary cells with fewer destinations.
using Routes = vector<vector<Target>>;

void emitRoutes(vector<string> &out, const Routes &routes, const string &args) {
    size_t fanout = 0;
    for (const auto &row : routes) {
        if (row.empty()) throw VulException("Missing concrete transaction target");
        fanout = std::max(fanout, row.size());
    }
    vector<Target> targets(routes.size());
    for (size_t edge = 0; edge < fanout; ++edge) {
        for (size_t i = 0; i < routes.size(); ++i)
            targets[i] = edge < routes[i].size() ? routes[i][edge] : Target{};
        if (fanout > 1) out.push_back("[&]() {\n");
        emitDispatch(out, targets, args);
        if (fanout > 1) out.push_back("}();\n");
    }
}

// Build the routing data once from the same concrete connections as RTL and
// scheduling. A source slot is (local object index, flattened request port).
void connect(const ModuleGenContext &ctx, Routes &targets, size_t source,
             const VulStaticReqServ &req, const VulReqServConnection &conn) {
    const bool local = conn.serv_instance.empty();
    const auto &owner = local ? ctx.mod : ctx.children.node(conn.serv_instance);
    const bool request = local && owner.requests.contains(conn.serv_name);
    const auto &dst = request ? owner.requests.at(conn.serv_name) : owner.services.at(conn.serv_name);
    const size_t first = conn.req_port_index < 0 ? 0 : conn.req_port_index;
    const size_t end = conn.req_port_index < 0 ? req.array_size : first + 1;
    for (size_t p = first; p < end; ++p) {
        string method = request && dst.is_arrayed ? portFlatName(conn.serv_name) : conn.serv_name;
        if (dst.is_arrayed)
            method += "<" + std::to_string(conn.serv_port_index < 0 ? p : conn.serv_port_index) + ">";
        auto &row = targets.at(source * req.array_size + p);
        row.push_back(local ? Target{"", 0, method} : childTarget(ctx, conn.serv_instance, method));
    }
}

void emitWrappers(ModuleGenContext &ctx) {
    std::map<std::pair<size_t, string>, Routes> routes;
    for (size_t i = 0; i < ctx.children.groups.size(); ++i) {
        const auto &nodes = ctx.children.groups[i].nodes;
        for (const auto &[name, req] : nodes.front()->requests)
            routes[{i, name}].resize(nodes.size() * req.array_size);
    }
    for (const auto &conn : ctx.mod.concrete_connections) {
        if (conn.req_instance.empty()) continue;
        const auto src = ctx.children.slots.at(conn.req_instance);
        const auto &group = ctx.children.groups[src.group];
        const auto &req = group.nodes.front()->requests.at(conn.req_name);
        auto &targets = routes.at({src.group, conn.req_name});
        connect(ctx, targets, src.index, req, conn);
    }
    auto &out = ctx.decl_public_field;
    for (const auto &[key, targets] : routes) {
        const auto &group = ctx.children.groups[key.first];
        const auto &child = *group.nodes.front();
        const auto &req = child.requests.at(key.second);
        string params = req.signatureArgOnly();
        if (group.indexed()) params = withIndex(params);
        else if (req.is_arrayed) out.push_back("template <uint32_t __vul_index = 0>\n");
        out.push_back(req.returnType() + " " + wrapperName(child, key.second) + "(" + params + ") {\n");
        emitRoutes(out, targets, req.signatureArgNameList());
        out.push_back("}\n");
    }
}

void emitServiceAliases(ModuleGenContext &ctx) {
    auto &out = ctx.decl_private_field;
    std::map<string, vector<VulStaticChildServiceUse>> groups;
    for (const auto &use : ctx.mod.child_service_uses) groups[use.alias_name].push_back(use);
    for (const auto &[name, uses] : groups) {
        const auto &first = uses.front();
        auto port = ctx.children.node(first.instance_name).services.at(first.service_name);
        const bool array_port = port.is_arrayed;
        port.name = name;
        port.port_dims = ctx.mod.child_service_shapes.at(name);
        port.is_arrayed = first.alias_indexed;
        port.array_size = uses.size();
        const auto &trace = ctx.portTrace(name);
        // A whole child port array is already indexed by a compile-time
        // coordinate. Forward that index directly, including bulk calls in
        // row-major order. Keep general routing for permutations and meshes.
        if (array_port && port.is_arrayed && std::all_of(uses.begin(), uses.end(), [&](const auto &use) {
                return use.instance_name == first.instance_name && use.service_name == first.service_name &&
                       use.alias_index == use.service_port_index;
            })) {
            const string method = first.service_name + "<__vul_index>";
            out.push_back("template<uint32_t __vul_index>\n");
            out.push_back(port.returnType() + " " + portFlatName(name) + "(" + port.signatureArgOnly() + ") {\n");
            trace.begin(out, port);
            emitDispatch(out, {childTarget(ctx, first.instance_name, method)}, port.signatureArgNameList());
            trace.end(out, port);
            out.push_back("}\n");
            out.push_back(portRequestFacade(port));
            continue;
        }
        vector<Target> targets(uses.size());
        for (const auto &use : uses) {
            string method = use.service_name;
            if (array_port) method += "<" + std::to_string(use.service_port_index) + ">";
            targets.at(use.alias_index) = childTarget(ctx, use.instance_name, method);
        }
        const string method = port.is_arrayed ? portFlatName(name) : name;
        const string params = port.is_arrayed ? withIndex(port.signatureArgOnly()) : port.signatureArgOnly();
        out.push_back(port.returnType() + " " + method + "(" + params + ") {\n");
        trace.begin(out, port);
        emitDispatch(out, targets, port.signatureArgNameList());
        trace.end(out, port);
        out.push_back("}\n");
        out.push_back(portRequestFacade(port, true));
    }
}

void emitQueryAliases(ModuleGenContext &ctx) {
    auto &out = ctx.decl_private_field;
    std::map<string, vector<VulStaticChildQueryUse>> groups;
    for (const auto &use : ctx.mod.child_query_uses) groups[use.alias_name].push_back(use);
    for (const auto &[name, uses] : groups) {
        const auto &first = uses.front();
        const auto &query = ctx.children.node(first.instance_name).queries.at(first.query_name);
        if (!(first.ret_type == query.ret_type))
            throw VulException("USE_CHILD_QUERY return type mismatch for alias " + name);
        const auto &shape = first.return_dims;
        const string type = query.ret_type.toString();
        const string result = portArrayType(type, shape);
        vector<Target> targets(uses.size());
        for (const auto &use : uses)
            targets.at(use.alias_index) = childTarget(ctx, use.instance_name, use.query_name);
        out.push_back(result + " " + name + "() const {\n");
        if (shape.empty()) {
            emitDispatch(out, targets, "");
        } else {
            out.push_back("auto read = [this](size_t __vul_index) -> " + type + " {\n");
            emitDispatch(out, targets, "");
            out.push_back("};\n" + result + " values{};\n");
            out.push_back("for (size_t i = 0; i < " + std::to_string(uses.size()) + "; ++i)\n");
            out.push_back(CodeTab + "values" + portRuntimeSubscript("i", shape) + " = read(i);\n");
            out.push_back("return values;\n");
        }
        out.push_back("}\n");
    }
}

} // namespace

void emitForwardService(ModuleGenContext &ctx, const VulStaticReqServ &port) {
    Routes targets(port.array_size);
    for (const auto &conn : ctx.mod.concrete_connections)
        if (conn.req_instance.empty() && conn.req_name == port.name && !conn.serv_instance.empty())
            connect(ctx, targets, 0, port, conn);
    if (!port.is_arrayed) {
        emitRoutes(ctx.impl_field, targets, port.signatureArgNameList());
        return;
    }
    auto &out = ctx.decl_private_field;
    const string name = "__vul_forward_" + port.name;
    out.push_back(port.returnType() + " " + name + "(" + withIndex(port.signatureArgOnly()) + ") {\n");
    emitRoutes(out, targets, port.signatureArgNameList());
    out.push_back("}\n");
    const string args = port.signatureArgNameList();
    ctx.impl_field.push_back("return " + name + "(IDX" + (args.empty() ? "" : ", " + args) + ");\n");
}

void emitHierarchy(ModuleGenContext &ctx) {
    emitChildStorage(ctx);
    emitWrappers(ctx);
    emitServiceAliases(ctx);
    emitQueryAliases(ctx);
}

} // namespace simgen::detail
