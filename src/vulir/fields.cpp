#include "declaration.hpp"

namespace vulir {
void lowerFields(const Node &node, Declaration &decl) {
    if (node.kind == "alias" || node.kind == "struct" || node.kind == "enum") {
        decl.bundle = std::make_shared<const Node>(node);
        return;
    }
    decl.attrs = node.attrs;
    decl.child = node.child;
    decl.from = node.from;
    decl.to = node.to;
    decl.left = node.left;
    decl.right = node.right;
    decl.dims = node.dims;
    decl.fields = node.fields;
    decl.bindings = node.bindings;
    decl.hash = node.hash;
}
} // namespace vulir
