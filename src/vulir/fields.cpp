#include "declaration.hpp"

namespace vulir {
namespace {
string childName(const Child &child) {
    string text = child.name;
    for (const auto &index : child.indices) text += "[" + index + "]";
    return text;
}

string asyncName(const AsyncRef &ref) {
    if (!ref.queue.empty()) return ref.queue + "." + ref.side;
    return ref.child ? childName(*ref.child) + "." + ref.port : ref.port;
}
} // namespace

// The existing specializer consumes string arguments. Only the individual
// arguments use that convention. Signatures, bindings, bundles and KeyHash stay structured.
void lowerFields(const Node &node, Declaration &decl) {
    if (node.kind == "alias" || node.kind == "struct" || node.kind == "enum") {
        decl.bundle = std::make_shared<const Node>(node);
        return;
    }
    auto &args = decl.args;
    if (node.kind == "connect") {
        for (const auto *endpoint : {&node.from.value(), &node.to.value()}) {
            if (endpoint->child) args.push_back(childName(*endpoint->child));
            args.push_back(endpoint->port);
        }
    } else if (node.kind == "connect_async") {
        args = {asyncName(node.left.value()), asyncName(node.right.value())};
    } else if (node.kind == "use_child_service" || node.kind == "use_child_query") {
        args = {childName(node.child.value()), node.attrs.at("port"), node.attrs.at("alias")};
        if (node.kind == "use_child_query") args.push_back(node.attrs.at("type"));
    }
    if (node.dims) {
        string dims = "dims=[";
        for (size_t i = 0; i < node.dims->size(); ++i) {
            if (i) dims += ", ";
            dims += node.dims->at(i);
        }
        args.push_back(dims + "]");
    }
    decl.fields = node.fields;
    decl.bindings = node.bindings;
    decl.hash = node.hash;
}
} // namespace vulir
