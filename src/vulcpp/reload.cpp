#include "reader.hpp"
#include <set>
#include <tuple>

namespace vulcpp {
using namespace vulir;
namespace {
struct ReloadItem {
    string id, parent, list, kind, name, file;
    vector<std::pair<string,string>> graph;
};
vector<ReloadItem> reloadItems(const Design &design) {
    vector<ReloadItem> result;
    auto add = [&](ReloadItem item) {
        auto it = design.document.origins.find(item.id);
        if (it!=design.document.origins.end()) {
            for (const auto &origin : it->second) {
                if (origin.kind=="graph" && !origin.object.empty()) item.graph.emplace_back(origin.uri,origin.object);
                if (origin.kind=="text" && item.file.empty()) item.file=origin.uri;
            }
        }
        result.push_back(std::move(item));
    };
    auto visit = [&](auto &&self,const vector<Node> &nodes,const string &parent,const string &list) -> void {
        for (const auto &n : nodes) {
            auto it=n.attrs.find("name");
            if (it==n.attrs.end()) it=n.attrs.find("alias");
            add({n.id,parent,list,n.kind,it==n.attrs.end() ? string{} : it->second});
            self(self,n.decls,n.id,"decls");
            self(self,n.states,n.id,"states");
            self(self,n.endpoints,n.id,"endpoints");
        }
    };
    for (const auto &u : design.document.units) {
        auto it=design.environment.sources.find(u.id);
        add({u.id,{},"units",u.kind,u.name,it==design.environment.sources.end() ? string{} : it->second.file});
        visit(visit,u.decls,u.id,"decls");
    }
    return result;
}
} // namespace

ReloadMatch matchReload(const Design &before,const Design &after) {
    auto old = reloadItems(before), current = reloadItems(after);
    // Graph object identities and structural identities occupy separate
    // namespaces. A conflicting graph origin must not fall back to an ordinal.
    using Key = std::tuple<string,string,string,string,string>;
    struct Index {
        std::map<std::pair<string,string>,vector<string>> objects;
        std::map<Key,vector<string>> declarations;
        std::set<string> conflicts;
    };
    auto key = [](const ReloadItem &item,const string &parent) -> Key {
        return {parent,item.list,item.kind,item.name,item.parent.empty() ? item.file : ""};
    };
    auto index = [&](const vector<ReloadItem> &items) {
        Index out;
        for (const auto &item : items) {
            if (item.graph.empty()) out.declarations[key(item,item.parent)].push_back(item.id);
            else {
                for (const auto &origin : item.graph) out.objects[origin].push_back(item.id);
                if (item.graph.size()>1) out.conflicts.insert(item.id);
            }
        }
        return out;
    };
    auto from=index(old), to=index(current);
    ReloadMatch result;
    for (const auto &item : old) {
        auto match = [&](const auto &prior,const auto &candidates) {
            if (prior.size()!=1 || from.conflicts.contains(item.id) || candidates.size()>1 ||
                (!candidates.empty() && to.conflicts.contains(candidates.front())))
                result.ambiguous.push_back(item.id);
            else if (candidates.empty()) result.invalidated.push_back(item.id);
            else result.matched.emplace(item.id,candidates.front());
        };
        if (!item.graph.empty()) {
            const auto &origin=item.graph.front();
            match(from.objects.at(origin),to.objects[origin]);
            continue;
        }
        if (item.parent.empty() ? item.file.empty() :
            (item.name.empty() || !result.matched.contains(item.parent))) {
            result.invalidated.push_back(item.id);
            continue;
        }
        const auto parent=item.parent.empty() ? string{} : result.matched.at(item.parent);
        match(from.declarations.at(key(item,item.parent)),to.declarations[key(item,parent)]);
    }
    return result;
}
} // namespace vulcpp
