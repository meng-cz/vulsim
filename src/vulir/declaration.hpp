#pragma once

#include "input.hpp"
#include <memory>
#include <span>

namespace vulir {

// Private mutable input of the specializer and handlers. Built only
// from L1. The argument prefix is a calling convention internal to Core.
// No declaration contains the source text of a nested declaration list.
struct Declaration {
    string id, name;
    std::size_t order = 0;
    Position pos{-1, -1};
    vector<string> args;
    std::map<string, string> attrs;
    optional<vector<string>> dims;
    optional<Child> child;
    optional<Endpoint> from, to;
    optional<AsyncRef> left, right;
    bool has_body = false;
    vector<string> body;
    vector<Position> body_pos;
    vector<Declaration> nested, endpoints, states, selected_body;
    vector<Binding> bindings;
    vector<Field> fields;
    std::shared_ptr<const Node> bundle; // Unexpanded type declaration, shared by resolver work items.
    optional<KeyHash> hash;
    SourceRef source;
    vector<string> portNames;
};

Declaration lowerBody(const Node &, const SourceInfo &);
void lowerFields(const Node &, Declaration &);
vector<Declaration> lowerDeclarations(UnitView, std::span<const Node>);
inline vector<Declaration> lowerDeclarations(UnitView input) {
    return lowerDeclarations(input, input.unit.decls);
}
vector<Declaration> lowerActuals(const vector<Binding> &, const string &, const SourceInfo &);

} // namespace vulir
