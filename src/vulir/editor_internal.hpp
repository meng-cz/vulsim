#pragma once
#include "operations.hpp"
#include "kinds.hpp"

#include <algorithm>
#include <set>

namespace vulir::editing {
using enum ErrorCode;
template<class T>
void exchangeItem(vector<T> &items, size_t index, optional<T> &saved) {
    if (saved) {
        items.insert(items.begin() + index, std::move(*saved));
        saved.reset();
    } else {
        saved.emplace(std::move(items.at(index)));
        items.erase(items.begin() + index);
    }
}

// Edits store indices, never references to vector elements. More recent
// edits are always undone before an older command uses its indices again.
struct Site {
    size_t unit;
    struct Step { ChildList list; size_t index; };
    vector<Step> steps;

    template<class D> auto &children(D &doc, ChildList list) const {
        auto *nodes = &doc.units.at(unit).decls;
        for (size_t i = 0; i < steps.size(); ++i) {
            auto &node = nodes->at(steps[i].index);
            const auto next = i + 1 < steps.size() ? steps[i + 1].list : list;
            nodes = next == ChildList::Endpoints ? &node.endpoints :
                    next == ChildList::States ? &node.states : &node.decls;
        }
        return *nodes;
    }
    template<class D> auto &node(D &doc) const {
        auto parent = *this;
        const auto step = parent.steps.back();
        parent.steps.pop_back();
        return parent.children(doc, step.list).at(step.index);
    }

    bool find(const vector<Node> &nodes, ChildList list, const string &id) {
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto &n = nodes[i];
            steps.push_back({list, i});
            if (n.id == id || find(n.decls, ChildList::Decls, id) ||
                find(n.endpoints, ChildList::Endpoints, id) || find(n.states, ChildList::States, id))
                return true;
            steps.pop_back();
        }
        return false;
    }
};

struct RelationIndex;
struct QueryCache {
    mutable optional<std::map<string,Site>> positions;
    std::shared_ptr<const RelationIndex> relations;
    EditorStats *stats = nullptr;
    optional<Site> find(const Document &doc, const string &id) const {
        if (!positions) {
            std::map<string,Site> table;
            auto visit = [&](auto &&self, Site &path, const vector<Node> &nodes, ChildList list) -> void {
                for (size_t i=0; i<nodes.size(); ++i) {
                    const auto &n=nodes[i];
                    path.steps.push_back({list,i});
                    table.emplace(n.id,path);
                    self(self,path,n.decls,ChildList::Decls);
                    self(self,path,n.endpoints,ChildList::Endpoints);
                    self(self,path,n.states,ChildList::States);
                    path.steps.pop_back();
                }
            };
            for (size_t i=0;i<doc.units.size();++i) {
                Site path{i,{}};
                table.emplace(doc.units[i].id,path);
                visit(visit,path,doc.units[i].decls,ChildList::Decls);
            }
            positions.emplace(std::move(table));
            ++stats->positionBuilds;
        }
        auto it = positions->find(id);
        if (it==positions->end()) return {};
        return it->second;
    }
};

inline optional<Site> findSite(const Document &doc, const string &id, const QueryCache *cache=nullptr) {
    if (cache) return cache->find(doc,id);
    for (size_t i = 0; i < doc.units.size(); ++i) {
        Site site{i, {}};
        auto &unit = doc.units[i];
        if (unit.id == id || site.find(unit.decls, ChildList::Decls, id)) return site;
    }
    return {};
}

template<class Map>
void exchangeKey(Map &live, Map &saved, const string &id) {
    auto old = live.extract(id);
    auto next = saved.extract(id);
    if (next) live.insert(std::move(next));
    if (old) saved.insert(std::move(old));
}

template<class Visit>
void subtreeIds(const Node &node, const Visit &visit) {
    visit(node.id);
    for (auto children : {&node.decls, &node.states, &node.endpoints})
        for (const auto &child : *children) subtreeIds(child, visit);
}

// A replacement retains identity-based origins. Removed descendants and
// obsolete compiler offsets travel with the command and return on undo.
struct Metadata {
    string unit;
    bool whole_unit = false;
    std::set<string> removed;
    std::set<string> changed;
    std::map<string, vector<Origin>> origins;
    Environment saved;
    SourceInfo positions;

    explicit Metadata(string unit) : unit(std::move(unit)) {}
    void collect(const Node &node, bool before) {
        subtreeIds(node, [&](const string &id) {
            if (before) {
                changed.insert(id);
                removed.insert(id);
            } else removed.erase(id);
        });
    }
    void exchange(Design &design) {
        for (const auto &id : removed) exchangeKey(design.document.origins, origins, id);
        auto &env = design.environment;
        if (whole_unit) {
            exchangeKey(env.sources, saved.sources, unit);
            if (removed.contains(unit)) exchangeKey(env.simulation_headers, saved.simulation_headers, unit);
        } else if (auto it = env.sources.find(unit); it != env.sources.end()) {
            for (const auto &id : changed) {
                exchangeKey(it->second.declarations, positions.declarations, id);
                exchangeKey(it->second.code, positions.code, id);
            }
        }
    }
};

inline Diagnostic operationFailure(ErrorCode code, string message, string target, string field, string path={}) {
    auto status = failure(code,std::move(message),std::move(path));
    status.target = std::move(target);
    status.field = std::move(field);
    return status;
}
inline void require(bool valid, ErrorCode code, const string &message,
                    const string &target={}, const string &field={}) {
    if (!valid) raiseDiagnostic(operationFailure(code,message,target,field));
}
inline Site object(const Document &doc, const string &id, const QueryCache *cache=nullptr,
                   const string &field="id", const string &target={}) {
    auto site = findSite(doc,id,cache);
    require(site.has_value(), IR_NOT_FOUND, "No such object: " + id,target.empty() ? id : target,field);
    return *site;
}
inline Site nodeSite(const Document &doc, const string &id, const QueryCache *cache=nullptr,
                     const string &field="id") {
    auto site = object(doc,id,cache,field);
    require(!site.steps.empty(),IR_SCOPE,"Expected a node: " + id,id,field);
    return site;
}
inline size_t unitIndex(const Document &doc, const string &id, const QueryCache *cache=nullptr) {
    auto site = object(doc,id,cache);
    require(site.steps.empty(),IR_SCOPE,"Expected a unit: " + id,id,"id");
    return site.unit;
}
inline const string &objectId(const Document &doc, const Site &site) {
    return site.steps.empty() ? doc.units.at(site.unit).id : site.node(doc).id;
}
inline const Node &node(const Design &d, const string &id) { return nodeSite(d.document,id).node(d.document); }
inline const Unit &unit(const Design &d, const string &id, const QueryCache *cache=nullptr) {
    return d.document.units.at(unitIndex(d.document,id,cache));
}
inline bool wire(const Node &n) { return n.kind=="connect" || n.kind=="connect_async"; }
inline string nameOf(const Node &n) {
    if (auto it = n.attrs.find("name"); it != n.attrs.end()) return it->second;
    if (auto it = n.attrs.find("alias"); it != n.attrs.end()) return it->second;
    return {};
}

class Editor : public VulOperationHandler {
public:
    using VulOperationHandler::queries;
    using VulOperationHandler::reversible;
    // Compose existing handlers against the same input. Removals are planned
    // in reverse document order, so preceding indices remain valid.
    void delegate(const Design &, const VulOperation &,
                  std::pair<std::string_view,std::string_view> fieldAlias={});
private:
    std::shared_ptr<vector<std::unique_ptr<VulOperationHandler>>> children_;
};
template<class T> class Adapter final : public Editor {
    OperationResult prepare(const Design &d, const VulOperation &op) override {
        return run(static_cast<Editor &>(*this), d, static_cast<const T &>(op));
    }
};
template<class... T> void install() { (RegisterOperation<T,Adapter<T>>{}, ...); }
ChangeSet compareDesigns(const Design &, const Design &);
References structuralGraph(const Document &);
void ensureRegistered();
vector<std::type_index> registeredTypes();
std::set<string> occupiedIds(const Document &);
string freshId(std::set<string> &, const string &base);
void registerQueries();
void registerPatches();
void registerTree();
void registerRelations();
void registerHardware();

FieldMap projectFields(const Node &, const vector<string> &);
FieldMap projectFields(const Unit &, const vector<string> &);
} // namespace vulir::editing
