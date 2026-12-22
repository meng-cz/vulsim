#pragma once

#include "configlib.h"
#include "type.h"
#include "errormsg.hpp"
#include <charconv>

namespace vulcomponent {

// Logical names only. Array coordinates are never interpreted as generated
// C++/SV identifiers. No wildcard can accidentally select the wrong instance.
struct InstanceSelector {
    string path, parent, leaf;
    vector<ConfigRealValue> indices;

    explicit InstanceSelector(const string &input) {
        if (input.empty()) return;
        auto invalid = [&] {
            throw VulException("E_ARG: --instance expects a concrete path such as top.lanes[1].queue, got " + input);
        };
        size_t pos = input.starts_with("sim::top::") ? 5 : input.starts_with("sim.top.") ? 4 : 0;
        while (pos < input.size()) {
            const auto start = pos;
            pos = input.find_first_of("[:.", pos);
            if (pos == string::npos) pos = input.size();
            leaf = input.substr(start,pos-start);
            if (!isValidIdentifier(leaf)) invalid();
            if (path.empty() && leaf != "top") path = "top";
            parent = path;
            path += (path.empty() ? "" : ".") + leaf;
            indices.clear();
            while (pos < input.size() && input[pos] == '[') {
                ConfigRealValue index{};
                auto [end,err] = std::from_chars(input.data()+pos+1,input.data()+input.size(),index);
                if (err != std::errc{} || index < 0 || end == input.data()+input.size() ||
                    *end != ']' || indices.size() >= 2 || parent.empty()) invalid();
                indices.push_back(index);
                path += "[" + std::to_string(index) + "]";
                pos = size_t(end-input.data())+1;
            }
            if (pos == input.size()) break;
            if (input[pos] == '.') ++pos;
            else if (input.compare(pos,2,"::") == 0) pos += 2;
            else invalid();
            if (pos == input.size()) invalid();
        }
        if (parent.empty()) invalid();
    }

    bool ancestor(const string &prefix) const {
        return path.size() > prefix.size() && path[prefix.size()] == '.' && path.starts_with(prefix);
    }
};

} // namespace vulcomponent
