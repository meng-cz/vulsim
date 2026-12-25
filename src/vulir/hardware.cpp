#include "editor_internal.hpp"

namespace vulir::editing {
namespace {
void addHardwareNode(Editor &e, const Design &d, const string &parentId, Node node) {
    e.delegate(d,AddNode{parentId,std::move(node)},{"parent_id","parentId"});
}

const Node &instance(const Design &d, const string &id) {
    const auto &n = node(d,id);
    require(n.kind=="instance",IR_SCOPE,"Expected an instance: " + id,id,"id");
    return n;
}
string mode(const Unit &u, const optional<Endpoint> &from, const optional<Endpoint> &to, LocalTarget target, const string &id) {
    if (from && !from->child) return "s_cs";
    if (!to || to->child) return "cr_cs";
    if (target==LocalTarget::Request) return "cr_r";
    if (target==LocalTarget::Service) return "cr_s";
    bool request = false, service = false;
    auto scan = [&](auto &&self, const vector<Node> &items) -> void {
        for (const auto &n : items) {
            if (n.kind=="when" || n.kind=="interface" || n.kind=="version") self(self,n.decls);
            if (nameOf(n)!=to->port) continue;
            request |= n.kind=="request";
            service |= n.kind=="service" || n.kind=="use_child_service";
        }
    };
    scan(scan,u.decls);
    require(!request || !service,IR_CONNECT,"Ambiguous local port, specify LocalTarget",id,"target");
    return request ? "cr_r" : "cr_s";
}
template<class T> void setEnd(PatchNode &patch, const string &key, optional<T> &end, const optional<ConnectionEnd> &value) {
    if (!value) return;
    if (std::holds_alternative<std::nullopt_t>(*value)) {
        patch.unset.push_back(key);
        end.reset();
    } else {
        auto supplied = std::get_if<T>(&*value);
        require(supplied,IR_CONNECT,"Wrong kind of connection endpoint",patch.id,key);
        end = *supplied;
        patch.set.emplace(key,*supplied);
    }
}
} // namespace

OperationResult run(Editor &e, const Design &d, const Connect &op) {
    auto parent = op.parentId;
    if (parent.empty()) {
        auto visit = [&](auto &&self, const auto &scope) -> void {
            auto matches = [&](const optional<Endpoint> &endpoint) {
                if (!endpoint || !endpoint->child) return true;
                return std::ranges::count_if(scope.decls,[&](const Node &n) {
                    return n.kind=="instance" && nameOf(n)==endpoint->child->name;
                })==1;
            };
            if (matches(op.from) && matches(op.to)) {
                require(parent.empty(),IR_SCOPE,"Ambiguous connection scope, specify parentId",op.id,"parentId");
                parent = scope.id;
            }
            for (const auto &n : scope.decls)
                if (n.kind=="when" || n.kind=="version") self(self,n);
        };
        require((op.from && op.from->child) || (op.to && op.to->child),IR_SCOPE,"Expected a child endpoint",op.id,"endpoint");
        for (const auto &u : d.document.units) if (u.kind=="module") visit(visit,u);
        require(!parent.empty(),IR_SCOPE,"Cannot infer connection scope, specify parentId",op.id,"parentId");
    }
    auto &u = d.document.units.at(object(d.document,parent,nullptr,"parentId").unit);
    auto id = op.id;
    if (id.empty()) {
        size_t i = 1;
        do id = "connection." + std::to_string(i++); while (findSite(d.document,id) || d.document.origins.contains(id));
    }
    Node n{"connect",id,{{"mode",mode(u,op.from,op.to,op.target,id)}}};
    n.from = op.from;
    n.to = op.to;
    addHardwareNode(e,d,parent,std::move(n));
    return {{},Rows{{{{"id",id}}}}};
}
OperationResult run(Editor &e, const Design &d, const ConnectAsync &op) {
    Node n{"connect_async",op.id};
    n.left = op.left;
    n.right = op.right;
    addHardwareNode(e,d,op.parentId,std::move(n));
    return {};
}
OperationResult run(Editor &e, const Design &d, const Reconnect &op) {
    const auto site = nodeSite(d.document,op.id);
    auto n = site.node(d.document);
    require(wire(n),IR_CONNECT,"Expected a connection",op.id,"id");
    PatchNode patch{op.id};
    if (n.kind=="connect") {
        setEnd(patch,"from",n.from,op.from);
        setEnd(patch,"to",n.to,op.to);
        auto local = op.target;
        if (!op.to && local==LocalTarget::Infer && n.to && !n.to->child)
            local = n.attrs.at("mode")=="cr_r" ? LocalTarget::Request : LocalTarget::Service;
        patch.set["attrs.mode"] = mode(d.document.units.at(site.unit),n.from,n.to,local,op.id);
    } else {
        setEnd(patch,"left",n.left,op.from);
        setEnd(patch,"right",n.right,op.to);
    }
    e.delegate(d,patch);
    return {};
}
OperationResult run(Editor &e, const Design &d, const Disconnect &op) {
    require(wire(node(d,op.value)),IR_CONNECT,"Expected a connection",op.value,"id");
    e.delegate(d,RemoveNode{op.value});
    return {};
}
OperationResult run(Editor &e, const Design &d, const ExposeChildPort &op) {
    require(op.endpoint.child.has_value(),IR_CONNECT,"Expected a child endpoint",op.id,"endpoint");
    Node n{op.queryType ? "use_child_query" : "use_child_service", op.id,
           {{"alias",op.alias},{"port",op.endpoint.port}}};
    n.child = op.endpoint.child;
    if (op.queryType) n.attrs["type"] = *op.queryType;
    n.fields = op.fields;
    n.dims = op.dims;
    addHardwareNode(e,d,op.parentId,std::move(n));
    return {};
}
OperationResult run(Editor &e, const Design &d, const UnexposeChildPort &op) {
    auto &n = node(d,op.value);
    require(n.kind=="use_child_query" || n.kind=="use_child_service",IR_CONNECT,"Expected an exposed port",op.value,"id");
    e.delegate(d,RemoveNode{op.value});
    return {};
}
OperationResult run(Editor &e, const Design &d, const CreateInstance &op) {
    Node n{"instance",op.id,{{"module",op.module},{"name",op.name}}};
    n.dims = op.dims;
    n.bindings = op.bindings;
    addHardwareNode(e,d,op.parentId,std::move(n));
    return {};
}
OperationResult run(Editor &e, const Design &d, const ReplaceInstance &op) {
    instance(d,op.id);
    e.delegate(d,SetAttribute{op.id,"module",op.module});
    return {};
}
OperationResult run(Editor &, const Design &d, const GetBindings &op) {
    return {{},instance(d,op.value).bindings};
}
OperationResult run(Editor &e, const Design &d, const SetBinding &op) {
    auto args = instance(d,op.id).bindings;
    auto it = std::ranges::find(args,op.binding.name,&Binding::name);
    if (it==args.end()) args.push_back(op.binding);
    else {
        require(std::ranges::count(args,op.binding.name,&Binding::name)==1,IR_BIND,"Ambiguous parameter binding",op.id,"name");
        *it = op.binding;
    }
    e.delegate(d,PatchNode{op.id,{{"bindings",std::move(args)}}});
    return {};
}
OperationResult run(Editor &e, const Design &d, const RemoveBinding &op) {
    auto args = instance(d,op.id).bindings;
    require(std::erase_if(args,[&](const auto &arg){ return arg.name==op.name; })>0,
            IR_NOT_FOUND,"Missing binding " + op.name,op.id,"name");
    e.delegate(d,PatchNode{op.id,{{"bindings",std::move(args)}}});
    return {};
}
OperationResult run(Editor &e, const Design &d, const ClearBindings &op) {
    instance(d,op.value);
    e.delegate(d,PatchNode{op.value,{},{"bindings"}});
    return {};
}
OperationResult run(Editor &e, const Design &d, const SetInstanceShape &op) {
    instance(d,op.id);
    e.delegate(d,PatchNode{op});
    return {};
}
OperationResult run(Editor &e, const Design &d, const SetClockConfig &op) {
    instance(d,op.id);
    PatchNode patch{op.id};
    auto clock = [&](string key, const optional<string> &value) {
        if (value) patch.set.emplace(key,*value);
        else patch.unset.push_back(key);
    };
    clock("attrs.clock_domain",op.domain);
    clock("attrs.clock_div",op.div);
    clock("attrs.clock_phase",op.phase);
    e.delegate(d,patch);
    return {};
}
OperationResult run(Editor &e, const Design &d, const SelectVersion &op) {
    const auto &u = unit(d,op.unitId);
    require(u.kind=="module",IR_SCOPE,"Expected a module",op.unitId,"unitId");
    const Node *selector = nullptr;
    size_t matches = 0;
    for (const auto &n : u.decls) {
        if (n.kind=="use_version") {
            require(!selector,IR_VERSION,"Multiple USE_VERSION selectors",op.unitId,"unitId");
            selector = &n;
        } else if (n.kind=="version" && nameOf(n)==op.name) ++matches;
    }
    require(matches==1,IR_VERSION,"Unknown or ambiguous version " + op.name,op.unitId,"name");
    if (selector) e.delegate(d,SetAttribute{selector->id,"name",op.name});
    else {
        string id = "use_version";
        for (size_t i=1; findSite(d.document,id); ++i) id = "use_version." + std::to_string(i);
        const size_t index = !u.decls.empty() && u.decls.front().kind=="interface";
        e.delegate(d,AddNode{u.id,{"use_version",id,{{"name",op.name}}},ChildList::Decls,index});
    }
    return {};
}
void registerHardware() {
    install<Connect,ConnectAsync,Reconnect,Disconnect,ExposeChildPort,UnexposeChildPort,CreateInstance,
            ReplaceInstance,GetBindings,SetBinding,RemoveBinding,ClearBindings,SetInstanceShape,SetClockConfig,SelectVersion>();
}
} // namespace vulir::editing
