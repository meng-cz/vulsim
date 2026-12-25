#include "editor_internal.hpp"

namespace vulir::editing {
std::set<string> occupiedIds(const Document &doc) {
    std::set<string> taken;
    for (const auto &u : doc.units) {
        taken.insert(u.id);
        for (const auto &n : u.decls) subtreeIds(n,[&](const string &id){ taken.insert(id); });
    }
    for (const auto &[id,_] : doc.origins) taken.insert(id);
    return taken;
}
string freshId(std::set<string> &taken, const string &base) {
    for (size_t n=1;;++n) {
        string suffix = ".copy" + std::to_string(n);
        auto id = base.substr(0,128-suffix.size()) + suffix;
        if (taken.insert(id).second) return id;
    }
}
namespace {
template<class T> size_t position(const vector<T> &items, const Placement &p, const string &target, bool moving=false) {
    const size_t size = items.size() - moving;
    if (!p.anchor.empty()) {
        size_t i = 0;
        for (const auto &item : items) {
            if (moving && item.id==target) continue;
            if (item.id==p.anchor) return i + p.after;
            ++i;
        }
        raiseDiagnostic(operationFailure(IR_NOT_FOUND,"Destination sibling not found: " + p.anchor,target,"where.anchor"));
    }
    require(p.index==append || p.index<=size,IR_INDEX,"Destination out of range",target,"where.index");
    return p.index==append ? size : p.index;
}
struct Parent {
    string id;
    ChildList list;
    size_t index;
};
Parent parentOf(const Document &doc, Site site) {
    auto last = site.steps.back();
    site.steps.pop_back();
    return {objectId(doc,site),last.list,last.index};
}
void move(Design &live, const Parent &from, const Parent &to) {
    auto &doc = live.document;
    auto &old = object(doc,from.id).children(doc,from.list);
    auto child = std::move(old.at(from.index));
    old.erase(old.begin()+from.index);
    // Removing a sibling can change an ancestor index of the destination.
    auto &next = object(doc,to.id).children(doc,to.list);
    next.insert(next.begin()+to.index,std::move(child));
}
template<class T> void reorder(vector<T> &items, size_t from, size_t to) {
    auto item = std::move(items.at(from));
    items.erase(items.begin()+from);
    items.insert(items.begin()+to,std::move(item));
}
struct Ids {
    std::set<string> taken;
    IdMap map;
    explicit Ids(const Document &doc) : taken(occupiedIds(doc)) {}
    string fresh(const string &base) { return freshId(taken, base); }
    template<class T> void assign(T &item, string requested = {}) {
        if (requested.empty()) requested = fresh(item.id);
        else require(taken.insert(requested).second,IR_ID,"ID already used: " + requested,item.id,"newId");
        map.emplace(item.id,requested);
        item.id = std::move(requested);
        for (auto &child : item.decls) assign(child);
        if constexpr (std::is_same_v<T,Node>) {
            for (auto &child : item.endpoints) assign(child);
            for (auto &child : item.states) assign(child);
        }
    }
};
template<class Map> Map copied(const Map &src, const IdMap &ids) {
    Map out;
    for (const auto &[oldId,newId] : ids)
        if (auto it=src.find(oldId); it!=src.end()) out.emplace(newId,it->second);
    return out;
}
template<class Map> void toggle(Map &live, Map &saved, const vector<string> &ids) {
    for (const auto &id : ids) exchangeKey(live,saved,id);
}
vector<string> values(const IdMap &map) {
    vector<string> out;
    for (const auto &[_,v] : map) out.push_back(v);
    return out;
}
OperationResult clone(Editor &editor, const Design &d, const CloneNode &op, const string &version = {}) {
    const auto &doc = d.document;
    auto from = nodeSite(doc,op.id);
    auto parent = parentOf(doc,from);
    auto dest = object(doc,op.parentId.empty() ? parent.id : op.parentId,nullptr,"parentId",op.id);
    auto list = op.list.value_or(op.parentId.empty() ? parent.list : ChildList::Decls);
    require(list==ChildList::Decls || (!dest.steps.empty() && (list==ChildList::Endpoints || list==ChildList::States)),
            IR_SCOPE,"Invalid clone destination",op.id,"list");
    auto index = position(dest.children(doc,list),op.where,op.id);
    auto item = from.node(doc);
    if (!version.empty()) item.attrs["name"] = version;
    Ids ids(doc);
    ids.assign(item,op.newId);
    auto origins = copied(doc.origins,ids.map);
    const auto &unitId = doc.units[dest.unit].id;
    SourceInfo info;
    if (auto it=d.environment.sources.find(unitId); from.unit==dest.unit && it!=d.environment.sources.end()) {
        info.declarations = copied(it->second.declarations,ids.map);
        info.code = copied(it->second.code,ids.map);
    }
    editor.reversible([dest,list,index,unitId,item=optional<Node>{std::move(item)},keys=values(ids.map),
                       origins=std::move(origins),info=std::move(info)](Design &live) mutable {
        exchangeItem(dest.children(live.document,list),index,item);
        toggle(live.document.origins,origins,keys);
        if (auto it=live.environment.sources.find(unitId); it!=live.environment.sources.end()) {
            toggle(it->second.declarations,info.declarations,keys);
            toggle(it->second.code,info.code,keys);
        }
    });
    return {{},std::move(ids.map)};
}
} // namespace

OperationResult run(Editor &e, const Design &d, const MoveNode &op) {
    const auto &doc = d.document;
    auto site = nodeSite(doc,op.id);
    auto dest = object(doc,op.parentId,nullptr,"parentId",op.id);
    require(op.list==ChildList::Decls || (!dest.steps.empty() &&
            (op.list==ChildList::Endpoints || op.list==ChildList::States)),IR_SCOPE,"Invalid destination list",op.id,"list");
    subtreeIds(site.node(doc),[&](const string &id) {
        require(id!=op.parentId,IR_SCOPE,"Cannot move a node into its own subtree",op.id,"parentId");
    });
    auto old = parentOf(doc,site);
    const bool same = old.id==op.parentId && old.list==op.list;
    Parent next{op.parentId,op.list,position(dest.children(doc,op.list),op.where,op.id,same)};
    // Origins are keyed by ID. Compiler offsets are relative to their source unit.
    auto metadata = std::make_shared<Metadata>(doc.units[site.unit].id);
    if (site.unit!=dest.unit)
        subtreeIds(site.node(doc),[&](const string &id){ metadata->changed.insert(id); });
    e.reversible([old,next,metadata](Design &live) { move(live,old,next); metadata->exchange(live); },
                 [old,next,metadata](Design &live) { move(live,next,old); metadata->exchange(live); });
    return {};
}
OperationResult run(Editor &e, const Design &d, const MoveUnit &op) {
    auto old = unitIndex(d.document,op.id);
    auto next = position(d.document.units,op.where,op.id,true);
    e.reversible([old,next](Design &live) mutable {
        reorder(live.document.units,old,next);
        std::swap(old,next);
    });
    return {};
}
OperationResult run(Editor &e, const Design &d, const CloneNode &op) { return clone(e,d,op); }
OperationResult run(Editor &e, const Design &d, const DuplicateVersion &op) {
    const auto site = nodeSite(d.document,op.id);
    require(site.node(d.document).kind=="version" && site.steps.size()==1 && !op.name.empty(),IR_VERSION,"Expected a named version",op.id,op.name.empty() ? "name" : "id");
    for (const auto &n : d.document.units[site.unit].decls)
        require(n.kind!="version" || nameOf(n)!=op.name,IR_VERSION,"Version already exists: " + op.name,op.id,"name");
    return clone(e,d,CloneNode{op.id,op.newId,{},After(op.id)},op.name);
}
OperationResult run(Editor &e, const Design &d, const CloneUnit &op) {
    auto item = unit(d,op.id);
    Ids ids(d.document);
    ids.assign(item,op.newId);
    if (!item.name.empty()) {
        auto used = [&](const string &name) {
            return std::ranges::find(d.document.units,name,&Unit::name)!=d.document.units.end();
        };
        auto name = op.name;
        if (name.empty() && !op.newId.empty()) {
            auto leaf = op.newId.substr(op.newId.find_last_of(".:")+1);
            if (!leaf.empty() && !(leaf[0]>='0' && leaf[0]<='9') && leaf.find('-')==string::npos && !used(leaf)) name = leaf;
        }
        if (name.empty()) {
            size_t i = 1;
            do name = item.name + "_copy" + std::to_string(i++); while (used(name));
        }
        require(!used(name),IR_ID,"Duplicate module name: " + name,op.id,"name");
        item.name = std::move(name);
    } else require(op.name.empty(),IR_SCOPE,"Unnamed unit cannot receive a module name",op.id,"name");
    for (auto &dep : item.dependencies) if (ids.map.contains(dep)) dep = ids.map.at(dep);
    Environment saved;
    if (auto it=d.environment.sources.find(op.id); it!=d.environment.sources.end()) {
        const auto &src = it->second;
        saved.sources.emplace(item.id,SourceInfo{src.file,copied(src.declarations,ids.map),copied(src.code,ids.map),src.actuals});
    }
    if (auto it=d.environment.simulation_headers.find(op.id); it!=d.environment.simulation_headers.end())
        saved.simulation_headers.emplace(item.id,it->second);
    auto origins = copied(d.document.origins,ids.map);
    e.reversible([index=d.document.units.size(),id=item.id,item=optional<Unit>{std::move(item)},saved=std::move(saved),
                  origins=std::move(origins),keys=values(ids.map)](Design &live) mutable {
        exchangeItem(live.document.units,index,item);
        toggle(live.document.origins,origins,keys);
        exchangeKey(live.environment.sources,saved.sources,id);
        exchangeKey(live.environment.simulation_headers,saved.simulation_headers,id);
    });
    return {{},std::move(ids.map)};
}
template<class T> OperationResult insert(Editor &e, const Design &d, const T &op, bool after) {
    auto parent = parentOf(d.document,nodeSite(d.document,op.anchor,nullptr,"anchor"));
    e.delegate(d,AddNode{parent.id,op.node,parent.list,parent.index+after});
    return {};
}
OperationResult run(Editor &e, const Design &d, const InsertBefore &op) { return insert(e,d,op,false); }
OperationResult run(Editor &e, const Design &d, const InsertAfter &op) { return insert(e,d,op,true); }
OperationResult run(Editor &e, const Design &d, const ReplaceSubtree &op) {
    auto site = nodeSite(d.document,op.id);
    auto item = op.node;
    if (item.id.empty()) item.id = op.id;
    Metadata meta(d.document.units[site.unit].id);
    meta.collect(site.node(d.document),true);
    meta.collect(item,false);
    e.reversible([site,item=std::move(item),meta=std::move(meta)](Design &live) mutable {
        std::swap(site.node(live.document),item);
        meta.exchange(live);
    });
    return {};
}
namespace {
// Exchange a contiguous sibling range with its container, keeping only the
// empty shell in history while the children are unwrapped.
OperationResult wrap(Editor &e, const Design &d, Site parent, size_t index, size_t count, optional<Node> shell) {
    Metadata meta(d.document.units[parent.unit].id);
    if (!shell) {
        auto &id = parent.children(d.document,ChildList::Decls)[index].id;
        meta.removed.insert(id);
        meta.changed.insert(id);
    }
    e.reversible([parent,index,count,shell=std::move(shell),meta=std::move(meta)](Design &live) mutable {
        auto &items = parent.children(live.document,ChildList::Decls);
        auto first = items.begin()+index;
        if (shell) {
            shell->decls.assign(std::make_move_iterator(first),std::make_move_iterator(first+count));
            items.erase(first,first+count);
            items.insert(items.begin()+index,std::move(*shell));
            shell.reset();
        } else {
            shell.emplace(std::move(*first));
            items.erase(first);
            items.insert(items.begin()+index,std::make_move_iterator(shell->decls.begin()),
                         std::make_move_iterator(shell->decls.end()));
            shell->decls.clear();
        }
        meta.exchange(live);
    });
    return {};
}
} // namespace
OperationResult run(Editor &e, const Design &d, const WrapNodes &op) {
    require(!op.ids.empty() && group(op.wrapper.kind) && op.wrapper.decls.empty(),IR_SCOPE,"Expected nodes and an empty container",op.wrapper.id,op.ids.empty() ? "ids" : "wrapper");
    auto parent = nodeSite(d.document,op.ids.front());
    const auto step = parent.steps.back();
    parent.steps.pop_back();
    require(step.list==ChildList::Decls,IR_SCOPE,"Wrap requires a declaration list",op.ids.front(),"ids");
    const auto &items = parent.children(d.document,step.list);
    std::set<string> selection(op.ids.begin(),op.ids.end());
    auto start = std::ranges::find_if(items,[&](const Node &n){ return selection.contains(n.id); });
    const size_t index = start-items.begin();
    require(selection.size()==op.ids.size() && items.size()-index>=selection.size(),IR_SCOPE,"Expected distinct siblings",op.ids.front(),"ids");
    for (size_t i=0;i<op.ids.size();++i)
        require(selection.contains(items[index+i].id),IR_SCOPE,"Expected contiguous siblings",op.ids.front(),"ids");
    auto shell = op.wrapper;
    if (shell.id.empty()) shell.id = Ids(d.document).fresh(shell.kind);
    auto result = wrap(e,d,parent,index,op.ids.size(),shell);
    result.value = Rows{{{{"id",shell.id}}}};
    return result;
}
OperationResult run(Editor &e, const Design &d, const UnwrapNode &op) {
    auto site = nodeSite(d.document,op.value);
    auto &n = site.node(d.document);
    require(group(n.kind) && n.endpoints.empty() && n.states.empty() && site.steps.back().list==ChildList::Decls,
            IR_SCOPE,"Only declaration containers without endpoints or states can be unwrapped",op.value,"id");
    size_t index = site.steps.back().index;
    site.steps.pop_back();
    return wrap(e,d,site,index,n.decls.size(),{});
}
void registerTree() {
    install<MoveNode,MoveUnit,CloneNode,CloneUnit,InsertBefore,InsertAfter,ReplaceSubtree,WrapNodes,UnwrapNode,DuplicateVersion>();
}
} // namespace vulir::editing
