#pragma once
#include "kinds.hpp"

namespace vulir {
struct FieldSpec {
    string key, type, path;
    bool writable = true, formatRequired = false;
    string syntax;
    vector<string> values, aliases;
    bool readable = true;
};
struct KindSpec {
    string name;
    bool unit;
    unsigned scopes;
    vector<ChildList> children;
    vector<FieldSpec> fields;
    const FieldSpec *canonicalField(const string &key) const;
    // Read projections additionally accept aliases.
    const FieldSpec *field(const string &key) const;
};
const vector<KindSpec> &describeKinds();
const KindSpec &describeKind(const string &kind);
} // namespace vulir
