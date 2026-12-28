#pragma once

#include "validation.hpp"
#include <algorithm>

namespace vulir::statics::tree {
using std::to_string;

inline const string &str(const Json &value) { return value.get_ref<const string &>(); }
inline string iid(size_t i) { return "I" + to_string(i); }
inline string cid(size_t i) { return "C" + to_string(i); }
inline string instancePath(size_t i) { return "/instances/" + to_string(i); }

[[noreturn]] inline void reject(const string &path, const string &message, ErrorCode code = ErrorCode::IR_CONNECT) {
    raiseDiagnostic(failure(code,message,path));
}

inline bool boundary(const Json &node) { return node.contains("clockDomain") || node.at("clockDiv") != 1; }

struct Domain {
    size_t root;
    vector<size_t> members;
};

// The clock emitter walks ChildLayout groups, which can interleave physical
// array coordinates when there are several variants of one slot.
inline vector<Domain> domains(const Json &rows) {
    vector<Domain> out;
    vector<std::pair<size_t,size_t>> stack{{0,0}};
    while (!stack.empty()) {
        auto [i, owner] = stack.back();
        stack.pop_back();
        const auto &row = rows.at(i);
        if (!i || boundary(row)) {
            owner = out.size();
            out.push_back({i,{}});
        }
        out[owner].members.push_back(i);
        std::map<std::pair<string,uint32_t>,size_t> ids;
        vector<vector<size_t>> groups;
        for (const auto &child : row.at("children")) {
            const auto j = staticIndex<'I'>(child.at("instance"));
            auto [entry, fresh] = ids.emplace(std::make_pair(str(child.at("slot")),
                rows.at(j).at("variant").get<uint32_t>()),groups.size());
            if (fresh) groups.emplace_back();
            groups[entry->second].push_back(j);
        }
        for (auto group = groups.rbegin(); group != groups.rend(); ++group)
            for (auto it = group->rbegin(); it != group->rend(); ++it)
                stack.emplace_back(*it,owner);
    }
    std::stable_sort(out.begin(),out.end(),[&](const Domain &a,const Domain &b) {
        return staticIndex<'C'>(rows.at(a.root).at("clock")) < staticIndex<'C'>(rows.at(b.root).at("clock"));
    });
    return out;
}
} // namespace vulir::statics::tree
