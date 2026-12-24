#include "editor_internal.hpp"

namespace vulir::editing {
namespace {
const vector<string> defaults{"id","kind","name"};

OperationResult list(const Design &d, const ListNodes &q, const string *name = nullptr, bool direct = false) {
    Rows rows;
    const auto &fields = q.fields.empty() ? defaults : q.fields;
    const auto depth = direct || !q.recursive ? std::min(q.maxDepth,size_t{1}) : q.maxDepth;
    auto matches = [&](const auto &object) {
        return q.kinds.empty() || std::ranges::find(q.kinds, object.kind) != q.kinds.end();
    };
    auto visit = [&](auto &&self, const auto &parent, size_t remaining) -> void {
        if (!remaining) return;
        auto walk = [&](const vector<Node> &list) {
            for (const auto &n : list) {
                if (matches(n) && (!name || nameOf(n)==*name))
                    rows.items.push_back(projectFields(n,fields));
                self(self,n,remaining-1);
            }
        };
        walk(parent.decls);
        if constexpr (std::is_same_v<std::decay_t<decltype(parent)>, Node>) {
            walk(parent.endpoints);
            walk(parent.states);
        }
    };
    if (q.parentId.empty()) {
        for (const auto &u : d.document.units) {
            if (name && u.name == *name && matches(u)) rows.items.push_back(projectFields(u,fields));
            visit(visit,u,depth);
        }
    } else {
        auto site = object(d.document,q.parentId);
        if (site.steps.empty()) visit(visit,d.document.units[site.unit],depth);
        else visit(visit,site.node(d.document),depth);
    }
    return {{},std::move(rows)};
}
} // namespace

OperationResult run(Editor &, const Design &d, const ListUnits &q) {
    Rows rows;
    for (const auto &u : d.document.units)
        if (q.kind.empty() || q.kind == u.kind)
            rows.items.push_back(projectFields(u,q.fields.empty() ? defaults : q.fields));
    return {{},std::move(rows)};
}
OperationResult run(Editor &, const Design &d, const ListNodes &q) { return list(d,q); }
OperationResult run(Editor &, const Design &d, const GetChildren &q) { return list(d,q,nullptr,true); }
OperationResult run(Editor &, const Design &d, const FindByName &q) { return list(d,q,&q.name); }
OperationResult run(Editor &, const Design &d, const ListConnections &q) {
    auto spec = q;
    spec.kinds = {"connect","connect_async"};
    if (spec.fields.empty()) spec.fields = {"id","kind","mode","from","to","left","right"};
    return list(d,spec);
}
OperationResult run(Editor &, const Design &d, const ListVersions &q) {
    const auto &u = unit(d,q.parentId);
    require(u.kind=="module",IR_SCOPE,"Expected a module");
    auto spec = q;
    spec.kinds = {"version"};
    return list(d,spec,nullptr,true);
}
OperationResult run(Editor &, const Design &d, const GetFields &q) {
    const auto site = object(d.document,q.id);
    auto fields = site.steps.empty() ? projectFields(d.document.units[site.unit], q.fields)
                                     : projectFields(site.node(d.document), q.fields);
    Rows rows;
    rows.items.push_back(std::move(fields));
    return {{},std::move(rows)};
}
OperationResult run(Editor &e, const Design &d, const GetParent &q) {
    auto site = nodeSite(d.document,q.value);
    site.steps.pop_back();
    return run(e,d,GetFields{objectId(d.document,site),defaults});
}
OperationResult run(Editor &, const Design &d, const GetLocation &q) {
    auto site = nodeSite(d.document,q.value);
    auto step = site.steps.back();
    site.steps.pop_back();
    return {{},NodeLocation{d.document.units[site.unit].id,objectId(d.document,site),step.list,step.index}};
}
OperationResult run(Editor &, const Design &d, const GetNodes &q) {
    std::map<string,const Node *> found;
    for (const auto &id : q.ids) found.emplace(id,nullptr);
    auto visit = [&](auto &&self, const vector<Node> &nodes) -> void {
        for (const auto &n : nodes) {
            if (auto it = found.find(n.id); it!=found.end()) it->second = &n;
            self(self,n.decls);
            self(self,n.endpoints);
            self(self,n.states);
        }
    };
    for (const auto &u : d.document.units) visit(visit,u.decls);
    vector<Node> result;
    Rows projected;
    for (const auto &id : q.ids) {
        require(found.at(id),IR_NOT_FOUND,"No such node: " + id);
        if (q.fields.empty()) result.push_back(*found.at(id));
        else projected.items.push_back(projectFields(*found.at(id),q.fields));
    }
    if (!q.fields.empty()) return {{},std::move(projected)};
    return {{},std::move(result)};
}
OperationResult run(Editor &, const Design &d, const ListImports &) {
    Rows rows;
    for (const auto &i : d.document.imports) rows.items.push_back({{"kind",i.kind},{"slot",i.slot}});
    return {{},std::move(rows)};
}
OperationResult run(Editor &, const Design &d, const GetStatistics &) {
    Statistics s;
    s.units = d.document.units.size();
    s.imports = d.document.imports.size();
    for (const auto &i : d.document.imports) s.assets += i.kind=="asset";
    static const std::set<string> resources{"register","wire","bram","rom","queue","async_queue",
        "set","map","sync_set","sync_map","priority_queue","priority_map","id_pool","linked_list"};
    auto count = [&](auto &&self, const vector<Node> &nodes) -> void {
        for (const auto &n : nodes) {
            ++s.nodes;
            ++s.byKind[n.kind];
            s.resources += resources.contains(n.kind);
            self(self,n.decls);
            self(self,n.endpoints);
            self(self,n.states);
        }
    };
    for (const auto &u : d.document.units) {
        s.modules += u.kind=="module";
        count(count,u.decls);
    }
    return {{},std::move(s)};
}
OperationResult run(Editor &, const Design &d, const GetInterface &q) {
    const auto &u = unit(d,q.value);
    require(u.kind=="module" || u.kind=="component_interface", IR_SCOPE,"Expected a module or component interface");
    if (!u.decls.empty() && u.decls.front().kind=="interface") return {{},u.decls.front().decls};
    auto extract = [&](auto &&self, const vector<Node> &nodes) -> vector<Node> {
        vector<Node> result;
        for (const auto &n : nodes) {
            if (n.kind=="when") {
                Node branch{n.kind,n.id,n.attrs};
                branch.decls = self(self,n.decls);
                if (!branch.decls.empty()) result.push_back(std::move(branch));
            } else if (byName(n.kind).scopes & scope::Public) {
                auto &item = result.emplace_back(n);
                item.body.reset();
                item.attrs.erase("ready");
            }
        }
        return result;
    };
    return {{},extract(extract,u.decls)};
}
void registerQueries() {
    install<ListUnits,ListNodes,GetChildren,FindByName,FindByKind,ListVersions,ListConnections,
            GetFields,GetParent,GetLocation,GetNodes,ListImports,GetStatistics,GetInterface>();
}
} // namespace vulir::editing
