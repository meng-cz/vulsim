#include "editor_internal.hpp"
#include <tuple>

namespace vulir {
namespace {
struct Record {
    PlacementInfo site;
    const Unit *unit;
    const Node *node;
};
using Records = std::map<string,Record>;
Records records(const Document &doc) {
    Records result;
    auto visit = [&](auto &&self, const vector<Node> &nodes, const string &parent, const string &list) -> void {
        for (size_t i=0; i<nodes.size(); ++i) {
            const auto &n = nodes[i];
            result.emplace(n.id, Record{{parent,list,i},nullptr,&n});
            self(self,n.decls,n.id,"decls");
            self(self,n.endpoints,n.id,"endpoints");
            self(self,n.states,n.id,"states");
        }
    };
    for (size_t i=0;i<doc.units.size();++i) {
        const auto &u = doc.units[i];
        result.emplace(u.id, Record{{{},"units",i},&u,nullptr});
        visit(visit,u.decls,u.id,"decls");
    }
    return result;
}

auto fields(const Unit &u) {
    return std::tie(u.kind,u.name,u.dependencies,u.actuals,u.includes);
}
auto fields(const Node &n) {
    return std::tie(n.kind,n.attrs,n.handshake,n.debug,n.dims,n.fields,n.bindings,n.members,n.enum_items,
                    n.items,n.hash,n.child,n.from,n.to,n.left,n.right,n.body,n.reset,n.init);
}

bool sameObject(const Record &a, const Record &b) {
    auto children = [](const auto &x,const auto &y) {
        return std::ranges::equal(x,y,{},&Node::id,&Node::id);
    };
    if (a.unit && b.unit)
        return fields(*a.unit)==fields(*b.unit) && children(a.unit->decls,b.unit->decls);
    return a.node && b.node && fields(*a.node)==fields(*b.node) &&
           children(a.node->decls,b.node->decls) && children(a.node->endpoints,b.node->endpoints) &&
           children(a.node->states,b.node->states);
}

// Field edits leave all IDs in place. Walk both trees in order in that
// common case and allocate placement tables only for structural changes.
template<class T>
bool compareInPlace(const vector<T> &before,const vector<T> &after,vector<string> &modified) {
    if (before.size()!=after.size()) return false;
    for (size_t i=0;i<before.size();++i) {
        const auto &a=before[i], &b=after[i];
        if (a.id!=b.id) return false;
        if (fields(a)!=fields(b)) modified.push_back(a.id);
        if (!compareInPlace(a.decls,b.decls,modified)) return false;
        if constexpr (std::is_same_v<T,Node>) {
            if (!compareInPlace(a.endpoints,b.endpoints,modified) ||
                !compareInPlace(a.states,b.states,modified)) return false;
        }
    }
    return true;
}
} // namespace

ChangeSet editing::compareDesigns(const Design &before, const Design &after) {
    ChangeSet out;
    if (compareInPlace(before.document.units,after.document.units,out.modified)) {
        std::ranges::sort(out.modified);
    } else {
        out.modified.clear();
        auto old = records(before.document), current = records(after.document);
        for (const auto &[id,r] : old) {
            auto it = current.find(id);
            if (it==current.end()) { out.removed.push_back(id); continue; }
            if (!sameObject(r,it->second)) out.modified.push_back(id);
            if (r.site!=it->second.site) out.moved.push_back({id,r.site,it->second.site});
        }
        for (const auto &[id,_] : current) if (!old.contains(id)) out.added.push_back(id);
    }
    out.entry = before.document.entry != after.document.entry;
    out.imports = before.document.imports != after.document.imports;
    out.origins = before.document.origins != after.document.origins;
    out.environment = before.environment != after.environment;
    return out;
}

BatchResult Project::commit(const EditPlan &plan, Coverage coverage) {
    BatchResult failureResult{{},plan.revision_,revision_,FailureStage::Plan};
    if (!identity_ || plan.owner_.lock()!=identity_ || plan.revision_!=revision_) {
        failureResult.status = failure(ErrorCode::IR_STALE,"Plan belongs to a different project or revision");
        failureResult.stage = FailureStage::Revision;
    } else if (!plan.blockers_.empty()) failureResult.status = plan.blockers_.front();
    else if (!plan.gaps_.empty() && coverage!=Coverage::LoadedStructureOnly)
        failureResult.status = failure(ErrorCode::IR_BIND,"Incomplete rename coverage");
    else {
        vector<const VulOperation *> commands;
        for (const auto &op : plan.operations_) commands.push_back(op.get());
        return applyBatchDetailed(plan.revision_,commands);
    }
    return failureResult;
}

EditPlan Project::planRename(const string &id, const string &name) const {
    using namespace editing;
    EditPlan plan(identity_,revision_);
    plan.target_ = id;
    plan.next_ = name;
    auto block = [&](string message, ErrorCode code = ErrorCode::IR_BIND) {
        plan.blockers_.push_back(failure(code,std::move(message),{}, {},id));
    };
    const auto &doc = document();
    auto site = findSite(doc,id);
    if (!site) { block("No such object: "+id,IR_NOT_FOUND); return plan; }
    const auto &owner = doc.units[site->unit];
    const bool module = site->steps.empty();
    if (module ? owner.kind!="module" : site->node(doc).kind!="instance") {
        block("Expected a module or instance",IR_SCOPE);
        return plan;
    }
    plan.old_ = module ? owner.name : nameOf(site->node(doc));
    if (plan.old_==name) return plan;
    if (!validName(name)) { block("Invalid identifier: "+name,IR_SCHEMA); return plan; }
    // Re-resolve the edited structure without touching the live provider or
    // constructing a second Project (which would run host extension handlers).
    auto before = structuralGraph(doc);
    auto preview = doc;
    auto change = [&](const string &key,const string &field) {
        plan.changes_.push_back({key,field,plan.old_,name});
    };
    if (module) {
        for (const auto &u : doc.units)
            if (u.id!=id && (u.kind=="module" || u.kind=="component_interface") &&
                (u.name==name || u.name==plan.old_)) block("Conflicting module "+u.name);
        preview.units[site->unit].name = name;
        plan.operations_.push_back(std::make_shared<PatchUnit>(id,FieldMap{{"name",name}}));
        change(id,"name");
        if (doc.entry && doc.entry->top==plan.old_) {
            preview.entry->top = name;
            plan.operations_.push_back(std::make_shared<SelectTop>(name,doc.entry->harness));
            change(id,"entry.top");
        }
    } else {
        auto version = [&](Site pos) {
            while (!pos.steps.empty()) {
                if (pos.node(doc).kind=="version") return pos.node(doc).id;
                pos.steps.pop_back();
            }
            return string{};
        };
        const auto selected = version(*site);
        auto conflicts = [&](auto &&self,const vector<Node> &nodes) -> void {
            for (const auto &n : nodes) {
                if (n.kind=="version" && !selected.empty() && selected!=n.id) continue;
                if (n.id!=id) {
                    for (const auto &symbol : declaredNames(n))
                        if (symbol.name==name || (n.kind=="instance" && symbol.name==plan.old_))
                            block("Conflicting declaration "+n.id);
                }
                self(self,n.decls);
                self(self,n.endpoints);
                self(self,n.states);
            }
        };
        conflicts(conflicts,owner.decls);
        site->node(preview).attrs["name"] = name;
        plan.operations_.push_back(std::make_shared<SetAttribute>(id,"name",name));
        change(id,"attrs.name");
    }
    std::set<string> aliases;
    for (const auto &edge : before.edges)
        if (edge.relation=="alias") aliases.insert(edge.source);
    std::map<string,FieldMap> patches;
    for (const auto &edge : before.edges) {
        if (edge.target!=id || edge.relation!=(module ? "module" : "instance")) continue;
        if (edge.uncertain) { block("Ambiguous reference from "+edge.source); continue; }
        auto &n = nodeSite(preview,edge.source).node(preview);
        if (module) {
            if (aliases.contains(n.id)) continue;
            n.attrs["module"] = name;
            patches[n.id]["attrs.module"] = name;
            change(n.id,"attrs.module");
        } else {
            auto end = [&](auto &value) {
                value->child->name = name;
                patches[n.id][edge.side] = *value;
                change(n.id,edge.side+".child.name");
            };
            if (edge.side=="from") end(n.from);
            else if (edge.side=="to") end(n.to);
            else if (edge.side=="left") end(n.left);
            else if (edge.side=="right") end(n.right);
            else if (edge.side=="child") {
                n.child->name = name;
                patches[n.id]["child"] = *n.child;
                change(n.id,"child.name");
            }
        }
    }
    for (auto &[key,fields] : patches)
        plan.operations_.push_back(std::make_shared<PatchNode>(key,std::move(fields)));

    if (module && doc.entry) {
        auto entryTargets = [](const Document &d) {
            vector<string> ids;
            for (const auto &u : d.units)
                if (u.kind=="module" && u.name==d.entry->top) ids.push_back(u.id);
            return ids;
        };
        if (entryTargets(doc)!=entryTargets(preview)) block("Rename changes entry resolution");
    }
    auto after = structuralGraph(preview);
    auto resolution = [](const References &graph) {
        vector<std::tuple<string,string,string,string,bool>> result;
        for (const auto &e : graph.edges)
            result.emplace_back(e.source,e.target,e.relation,e.side,e.uncertain);
        return result;
    };
    if (resolution(before)!=resolution(after)) block("Rename changes structural resolution");
    for (const auto &issue : before.issues) {
        if (issue.reason=="cyclic module alias" ||
            (module && (issue.reason=="ambiguous or conditional alias" || issue.reason=="ambiguous module")))
            block(issue.reason+": "+issue.symbol);
        else plan.gaps_.push_back(issue);
    }
    if (provider_) plan.gaps_.push_back({id,{},"unloaded provider units"});
    for (const auto &[key,record] : records(doc)) {
        auto n = record.node;
        if (!n) {
            if (!record.unit->actuals.empty()) plan.gaps_.push_back({key,{},"harness arguments"});
            continue;
        }
        if (n->body || n->reset || n->init) plan.gaps_.push_back({key,{},"behavior code"});
        auto indexed = [](const auto &end) { return end && end->child && !end->child->indices.empty(); };
        if ((n->dims && !n->dims->empty()) || !n->bindings.empty() || n->hash ||
            !n->fields.empty() || !n->members.empty() || !n->enum_items.empty() ||
            (n->child && !n->child->indices.empty()) || indexed(n->from) || indexed(n->to) ||
            indexed(n->left) || indexed(n->right) ||
            std::ranges::any_of(n->attrs,[](const auto &pair) {
                return pair.first!="name" && pair.first!="module" && pair.first!="alias" && pair.first!="port" && pair.first!="mode";
            })) plan.gaps_.push_back({key,{},"expressions and selectors"});
    }
    return plan;
}
} // namespace vulir
