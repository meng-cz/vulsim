#pragma once

#include "model.hpp"
#include <string_view>
#include <span>

namespace vulir {
namespace scope {
enum Scope : unsigned {
    Header = 1, Flat = 2, Public = 4, Implementation = 8, Harness = 16, Wrapper = 32,
    Pipeline = 64, FixedEndpoint = 128, StagedEndpoint = 256, Stage = 512,
    Module = Flat | Implementation, Signature = Flat | Public, Port = Signature | Harness
};
} // namespace scope

// Appendix A. Only scalar string fields are stored in Node::attrs. In most
// cases the positional fields for the handler adapter are the required ones.
struct Kind {
    std::string_view name, spelling;
    unsigned scopes;
    vector<string> required;
    vector<string> optional = {};
    vector<string> prefix = required;
};

// Names introduced by a declaration, including explicit aliases and literals.
// The enclosing node supplies the identity for every returned name.
struct DeclaredName {
    string name;
    bool port;
};
vector<DeclaredName> declaredNames(const Node &);

std::span<const Kind> nodeKinds();
const Kind *findKind(std::string_view);
const Kind &bySpelling(std::string_view);
const Kind &byName(std::string_view);

inline bool connection(const string &kind) {
    return kind == "connect" || kind == "connect_async" ||
           kind == "use_child_service" || kind == "use_child_query";
}
inline bool group(const string &kind) {
    return kind == "interface" || kind == "version" || kind == "when" || kind == "staged_pipeline";
}
} // namespace vulir
