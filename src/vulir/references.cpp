#include "editor_internal.hpp"

namespace vulir::editing {
namespace {
struct Declaration {
    const Unit *unit;
    const Node *node;
    string version;
    vector<string> guards;
    bool inInterface;
};

// Index only loaded, unexpanded declarations. No file I/O, selection of
// versions, evaluation of WHEN expressions or behavioral symbol guessing.
class Graph {
    vector<Declaration> declarations;
    std::map<string,vector<const Unit *>> modules;
    std::map<string,const Unit *> units;
    std::map<std::pair<string,string>,vector<const Declaration *>> symbols;
    std::set<string> assets;
    std::map<string,vector<const Declaration *>> headerTypes;
    vector<Reference> edges;
    vector<ReferenceIssue> issues;

    void index(const Unit &u, const vector<Node> &list, const string &version, const vector<string> &guards, bool inInterface = false) {
        for (const auto &n : list) {
            declarations.push_back({&u,&n,version,guards,inInterface});
            auto nested = guards;
            if (n.kind=="when") nested.push_back(n.id);
            index(u,n.decls,n.kind=="version" ? n.id : version,nested,inInterface || n.kind=="interface");
            index(u,n.endpoints,version,nested,inInterface || n.kind=="interface");
            index(u,n.states,version,nested,inInterface || n.kind=="interface");
        }
    }
    void issue(const string &source, const string &name, string reason) {
        issues.push_back({source,name,std::move(reason)});
    }
    struct Candidate { const Declaration *decl; bool uncertain; };
    template<class Match>
    vector<Candidate> lookup(const Declaration &source, const Unit &u, const string &name, Match accept) const {
        vector<Candidate> out;
        auto found = symbols.find({u.id,name});
        if (found==symbols.end()) return out;
        for (auto *item : found->second) {
            if (!accept(*item->node)) continue;
            const bool local = source.unit==&u;
            if (local && !source.version.empty() && !item->version.empty() && source.version!=item->version) continue;
            const bool guardsMatch = local && source.guards.size()>=item->guards.size() &&
                std::equal(item->guards.begin(),item->guards.end(),source.guards.begin());
            const bool conditional = (!item->version.empty() && (!local || source.version!=item->version)) ||
                                     (!item->guards.empty() && !guardsMatch);
            out.push_back({item,conditional});
        }
        // An implementation of an explicit interface is not a second public port.
        if (std::ranges::any_of(out,[](const Candidate &c){ return c.decl->inInterface; }))
            std::erase_if(out,[](const Candidate &c){ return !c.decl->inInterface; });
        if (out.size()>1) for (auto &c : out) c.uncertain = true;
        return out;
    }

    std::map<string,vector<std::pair<const Unit *,bool>>> targets;
    void bindings(const Declaration &site, const Unit &target, bool ambiguous) {
        const auto &id = site.node->id;
        for (const auto &arg : site.node->bindings) {
            auto formals = lookup(site,target,arg.name,[](const Node &n) {
                return n.kind=="parameter" || n.kind=="bool_parameter" ||
                       n.kind=="option_parameter" || n.kind=="type_parameter";
            });
            if (formals.size()!=1 || formals.front().uncertain)
                issue(id,arg.name,"unknown or ambiguous parameter");
            for (auto [formal,uncertain] : formals)
                edges.push_back({id,formal->node->id,"binding",arg.name,{},ambiguous || uncertain});
        }
    }
    void bindingTypes(const Declaration &site) {
        // Resolve only whole type names. Do not tokenize type expressions or behavior.
        for (const auto &arg : site.node->bindings) {
            if (arg.form!="type") continue;
            auto types = lookup(site,*site.unit,arg.value,[](const Node &n) {
                return n.kind=="struct" || n.kind=="enum" || n.kind=="alias" || n.kind=="type_parameter";
            });
            if (types.empty() && headerTypes.contains(arg.value))
                for (auto *type : headerTypes.at(arg.value)) types.push_back({type,false});
            if (types.size()>1 || (!types.empty() && types.front().uncertain))
                issue(site.node->id,arg.value,"ambiguous or conditional type");
            for (auto [type,uncertain] : types)
                edges.push_back({site.node->id,type->node->id,"type",arg.name,{},uncertain || types.size()>1});
        }
    }
    void module(const Declaration &site) {
        bindingTypes(site);
        const auto &source = site.node->id;
        string name = site.node->attrs.at("module");
        std::set<string> visited;
        while (true) {
            if (!visited.insert(name).second) return issue(source,name,"cyclic module alias");
            auto aliases = lookup(site,*site.unit,name,[](const Node &n){ return n.kind=="module_alias"; });
            if (aliases.empty()) break;
            for (auto [alias,uncertain] : aliases)
                edges.push_back({source,alias->node->id,"alias",{}, {}, uncertain});
            if (aliases.size()!=1 || aliases.front().uncertain) return issue(source,name,"ambiguous or conditional alias");
            name = aliases.front().decl->node->attrs.at("module");
        }
        auto it = modules.find(name);
        if (it==modules.end()) return issue(source,name,"module not loaded");
        bool ambiguous = it->second.size()!=1;
        if (ambiguous) issue(source,name,"ambiguous module");
        for (auto *target : it->second) {
            edges.push_back({source,target->id,"module",{}, {},ambiguous});
            bindings(site,*target,ambiguous);
            targets[source].emplace_back(target,ambiguous);
        }
    }

    void endpoint(const Declaration &site, string side, const optional<Child> &child, const string &name,
                  const string &kind) {
        const auto &id = site.node->id;
        const auto indices = child ? child->indices : vector<string>{};
        auto port = [&](const Unit &u, bool indirect) {
            auto matches = lookup(site,u,name,[&](const Node &n) {
                if (kind=="async") return n.kind=="async_enq" || n.kind=="async_deq";
                if (kind=="service" && n.kind=="use_child_service") return true;
                if (kind=="query" && n.kind=="use_child_query") return true;
                return n.kind==kind;
            });
            if (matches.empty()) return issue(id,name,"unresolved " + side);
            for (auto [item,uncertain] : matches) {
                if (uncertain) issue(id,name,"ambiguous or conditional " + side);
                edges.push_back({id,item->node->id,kind=="async_queue" ? "queue" : "port",
                                 side,indices,indirect || uncertain});
            }
        };
        if (!child) return port(*site.unit,false);
        const auto instances = lookup(site,*site.unit,child->name,[](const Node &n){ return n.kind=="instance"; });
        if (instances.empty()) return issue(id,child->name,"unresolved child");
        for (auto [inst,uncertain] : instances) {
            const auto &instId = inst->node->id;
            if (uncertain) issue(id,child->name,"ambiguous or conditional child");
            edges.push_back({id,instId,"instance",side,indices,uncertain});
            if (!targets.contains(instId)) issue(id,child->name,"child module unavailable");
            else for (auto [u,ambiguous] : targets.at(instId)) port(*u,uncertain || ambiguous);
        }
    }
    void connect(const Declaration &item) {
        const auto &n = *item.node;
        if (n.kind=="connect") {
            const auto &mode = n.attrs.at("mode");
            if (n.from) endpoint(item,"from",n.from->child,n.from->port,mode=="s_cs" ? "service" : "request");
            else issue(n.id,"from","missing endpoint");
            if (n.to) endpoint(item,"to",n.to->child,n.to->port,mode=="cr_r" ? "request" : "service");
            else issue(n.id,"to","missing endpoint");
        } else if (n.kind=="connect_async") {
            auto add = [&](const optional<AsyncRef> &ref, const string &side) {
                if (!ref) return issue(n.id,side,"missing endpoint");
                if (ref->queue.empty()) endpoint(item,side,ref->child,ref->port,"async");
                else endpoint(item,side,{},ref->queue,"async_queue");
            };
            add(n.left,"left");
            add(n.right,"right");
        } else if (n.child) {
            endpoint(item,"child",n.child,n.attrs.at("port"),n.kind=="use_child_query" ? "query" : "service");
        } else issue(n.id,"child","missing child");
    }
public:
    explicit Graph(const Document &doc) {
        for (const auto &i : doc.imports) if (i.kind=="asset") assets.insert(i.slot);
        for (const auto &u : doc.units) {
            units.emplace(u.id,&u);
            if (u.kind=="module" || u.kind=="component_interface") modules[u.name].push_back(&u);
            index(u,u.decls,{},{});
        }
        for (const auto &item : declarations) {
            auto name = nameOf(*item.node);
            if (!name.empty()) symbols[{item.unit->id,name}].push_back(&item);
            const auto &kind = item.node->kind;
            if (item.unit->kind=="header" && (kind=="struct" || kind=="alias" || kind=="enum"))
                headerTypes[name].push_back(&item);
        }
        for (const auto &u : doc.units) for (const auto &dep : u.dependencies) {
            bool missing = !units.contains(dep) || units.at(dep)->kind!="header";
            edges.push_back({u.id,dep,"header",{}, {},missing});
            if (missing) issue(u.id,dep,"header not loaded");
        }
        for (const auto &item : declarations)
            if (item.node->kind=="instance" || item.node->kind=="module_alias") module(item);
        for (const auto &item : declarations) {
            const auto &n = *item.node;
            if (connection(n.kind)) connect(item);
            else if (n.kind=="rom") {
                auto &slot = n.attrs.at("init");
                edges.push_back({n.id,slot,"asset",{}, {},!assets.contains(slot)});
                if (!assets.contains(slot)) issue(n.id,slot,"unknown asset slot");
            } else if (n.kind=="use_version" || n.kind=="request_at") {
                const auto kind = n.kind=="use_version" ? "version" : "request";
                auto matches = lookup(item,*item.unit,nameOf(n),[&](const Node &target){ return target.kind==kind; });
                if (matches.size()!=1 || matches.front().uncertain) issue(n.id,nameOf(n),"unresolved or ambiguous declaration");
                for (auto [target,uncertain] : matches) edges.push_back({n.id,target->node->id,kind,{}, {},uncertain});
            }
        }
    }
    // The temporary resolver owns all pointer-based symbol tables.
    // Only value records cross the revision boundary into the query cache.
    friend struct vulir::editing::RelationIndex;
};
} // namespace

struct RelationIndex {
    vector<Reference> edges;
    vector<ReferenceIssue> issues;
    std::set<string> assets;
    std::map<string,string> kinds;
    std::map<string,vector<size_t>> incomingById, outgoingById;
    explicit RelationIndex(const Document &doc) {
        Graph resolved(doc);
        edges=std::move(resolved.edges);
        issues=std::move(resolved.issues);
        assets=std::move(resolved.assets);
        for (const auto &[id,u] : resolved.units) kinds.emplace(id,u->kind);
        for (const auto &item : resolved.declarations) kinds.emplace(item.node->id,item.node->kind);
        for (size_t i=0;i<edges.size();++i) {
            incomingById[edges[i].target].push_back(i);
            outgoingById[edges[i].source].push_back(i);
        }
    }
    static void add(References &result, std::set<string> &seen, const Reference &edge, bool incoming) {
        const auto &id = incoming ? edge.source : edge.target;
        if (seen.insert(id).second) result.ids.push_back(id);
        result.edges.push_back(edge);
        if (edge.uncertain) result.complete = false;
    }
    enum class Query { Out, In, Instances, Related, Ports, Graph, Assets };
    References select(const Document &doc, Query how, const string &id, const QueryCache *cache) const {
        const bool scoped = how==Query::Graph || how==Query::Assets;
        const bool incoming = how==Query::In || how==Query::Related || how==Query::Instances;
        const bool slot = assets.contains(id) && !kinds.contains(id);
        if (!scoped) require(kinds.contains(id) || slot, IR_NOT_FOUND,"Unknown object " + id,id,"id");
        if (how==Query::Instances)
            require(!slot && (kinds.at(id)=="module" || kinds.at(id)=="component_interface"),
                    IR_SCOPE,"Expected a module");
        std::set<string> selected;
        if (scoped && !id.empty()) {
            auto site = object(doc,id,cache);
            auto collect = [&](const string &key){ selected.insert(key); };
            selected.insert(id);
            if (site.steps.empty()) {
                for (const auto &n : doc.units[site.unit].decls) subtreeIds(n,collect);
            } else subtreeIds(site.node(doc),collect);
        }
        auto inScope = [&](const string &source) { return id.empty() || selected.contains(source); };
        auto isConnection = [&](const string &source) {
            auto it=kinds.find(source);
            return it!=kinds.end() && (it->second=="connect" || it->second=="connect_async");
        };
        References result;
        std::set<string> seen;
        // Incoming searches cannot prove absence when a source was unresolved.
        for (const auto &issue : issues)
            if (incoming || how==Query::Ports || (scoped ? inScope(issue.source) : issue.source==id))
                result.issues.push_back(issue);
        result.complete = result.issues.empty();
        std::set<std::pair<string,string>> opposite;
        if (how==Query::Ports) {
            for (const auto &edge : edges) if (edge.target==id && isConnection(edge.source)) {
                const auto &side = edge.side;
                opposite.emplace(edge.source,side=="from" ? "to" : side=="to" ? "from" : side=="left" ? "right" : "left");
            }
        }
        auto consider = [&](const Reference &edge) {
            if (scoped) {
                if (!inScope(edge.source) || (how==Query::Assets && edge.relation!="asset")) return;
            } else if (how==Query::Ports) {
                if (!opposite.contains({edge.source,edge.side}) || edge.relation=="instance") return;
            } else if (incoming) {
                if (edge.target!=id || (edge.relation=="asset")!=slot) return;
                if (how==Query::Instances && (edge.relation!="module" || kinds.at(edge.source)!="instance")) return;
                if (how==Query::Related && !isConnection(edge.source)) return;
            } else if (edge.source!=id) return;
            add(result,seen,edge,incoming);
        };
        if (scoped || how==Query::Ports) {
            for (const auto &edge : edges) consider(edge);
        } else {
            const auto &table=incoming ? incomingById : outgoingById;
            if (auto it=table.find(id);it!=table.end())
                for (auto i : it->second) consider(edges[i]);
        }
        return result;
    }
};
using Query = RelationIndex::Query;
static References select(Editor &e, const Document &doc, Query how, const string &id) {
    auto cache=e.queries();
    if (!cache) return RelationIndex(doc).select(doc,how,id,nullptr);
    if (!cache->relations) {
        cache->relations=std::make_shared<RelationIndex>(doc);
        ++cache->stats->graphBuilds;
    }
    return cache->relations->select(doc,how,id,cache);
}

References structuralGraph(const Document &doc) {
    return RelationIndex(doc).select(doc,Query::Graph,{},nullptr);
}

OperationResult run(Editor &e, const Design &d, const FindReferences &q) {
    return {{},select(e,d.document,Query::In,q.value)};
}
OperationResult run(Editor &e, const Design &d, const GetDependents &q) {
    return {{},select(e,d.document,Query::In,q.value)};
}
OperationResult run(Editor &e, const Design &d, const GetDependencies &q) {
    return {{},select(e,d.document,Query::Out,q.value)};
}
OperationResult run(Editor &e, const Design &d, const GetModuleInstances &q) {
    return {{},select(e,d.document,Query::Instances,q.value)};
}
OperationResult run(Editor &e, const Design &d, const GetDependencyGraph &q) {
    return {{},select(e,d.document,Query::Graph,q.scope)};
}
OperationResult run(Editor &e, const Design &d, const GetReferencedAssets &q) {
    return {{},select(e,d.document,Query::Assets,q.scope)};
}
OperationResult run(Editor &e, const Design &d, const GetConnectionEndpoints &q) {
    const auto &n = nodeSite(d.document,q.value,e.queries()).node(d.document);
    require(wire(n),IR_CONNECT,"Expected a connection");
    auto refs = select(e,d.document,Query::Out,q.value);
    refs.from = n.from;
    refs.to = n.to;
    refs.left = n.left;
    refs.right = n.right;
    return {{},std::move(refs)};
}
OperationResult run(Editor &e, const Design &d, const GetConnectedPorts &q) {
    return {{},select(e,d.document,Query::Ports,q.value)};
}
OperationResult run(Editor &e, const Design &d, const GetRelatedConnections &q) {
    return {{},select(e,d.document,Query::Related,q.value)};
}
OperationResult run(Editor &e, const Design &d, const DisconnectAll &op) {
    auto refs = select(e,d.document,Query::Related,op.value);
    require(!refs.ids.empty(),IR_NOT_FOUND,"No matching connections",op.value,"id");
    for (const auto &edge : refs.edges)
        require(!edge.uncertain,IR_CONNECT,"Ambiguous connection " + edge.source,op.value,"id");
    for (auto it=refs.ids.rbegin(); it!=refs.ids.rend(); ++it) e.delegate(d,RemoveNode{*it});
    return {};
}
void registerRelations() {
    install<FindReferences,GetDependents,GetDependencies,GetModuleInstances,GetDependencyGraph,
            GetReferencedAssets,GetConnectionEndpoints,GetConnectedPorts,GetRelatedConnections,DisconnectAll>();
}
} // namespace vulir::editing
