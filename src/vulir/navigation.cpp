#include "navigation.hpp"

namespace vulir {
namespace {
using Visitor = std::function<void(const Location &)>;

void visitNodes(const vector<Node> &nodes, const string &path, const string &unit, const Visitor &visit) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto &node = nodes[i];
        const string base = path + "/" + std::to_string(i);
        visit({base, unit, node.id});
        if (!node.decls.empty()) visitNodes(node.decls, base + "/decls", unit, visit);
        if (!node.endpoints.empty()) visitNodes(node.endpoints, base + "/endpoints", unit, visit);
        if (!node.states.empty()) visitNodes(node.states, base + "/states", unit, visit);
    }
}
} // namespace

void visitUnitNodes(const Unit &unit, const Visitor &visit) {
    visitNodes(unit.decls,"/decls",unit.id,visit);
}

void visitElements(const Document &doc, const Visitor &visit) {
    for (size_t i = 0; i < doc.units.size(); ++i) {
        const auto &unit = doc.units[i];
        const string path = "/units/" + std::to_string(i);
        visit({path, unit.id, {}});
        visitNodes(unit.decls, path + "/decls", unit.id, visit);
    }
}

Location locate(const Document &doc, const string &id) {
    Location result;
    if (!id.empty()) visitElements(doc, [&](const Location &loc) {
        if ((loc.node_id.empty() ? loc.unit_id : loc.node_id) == id) result = loc;
    });
    return result;
}
} // namespace vulir
