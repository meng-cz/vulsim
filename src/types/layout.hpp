#pragma once

#include "bundlelib.h"

#include <set>

namespace vulgeneric {

struct PackedField {
    string name, type;
    uint32_t offset, width;
    vector<ConfigRealValue> dimensions;
};

struct PackedType {
    string name, kind;
    bool is_signed = false;
    uint32_t width = 0;
    vector<PackedField> fields;
    vector<pair<string, uint64_t>> values;
};

// A module or public interface owns one lexical table. Descriptors use
// type names as references and keep large arrays compressed.
class PackedLayout {
    const VulStaticBundleLib &bundles;
    std::set<string> visiting;
    map<string, PackedType> descriptors;
public:
    explicit PackedLayout(const VulStaticBundleLib &bundles) : bundles(bundles) {}
    const PackedType &type(const VulStaticTypeSignature &signature);
    const auto &types() const { return descriptors; }
};

// Transparent scalar aliases have one canonical type. An array alias is
// retained as a first-class spelling so downstream C++ can name its shape.
VulStaticTypeSignature canonicalType(VulStaticTypeSignature type, const VulStaticBundleLib &bundles);

} // namespace vulgeneric
