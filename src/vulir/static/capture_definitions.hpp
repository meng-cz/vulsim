#pragma once

#include "definitions.hpp"
#include "types/layout.hpp"
#include "vulir/document_json.hpp"

namespace vulir::statics {
Json captureBlock(const vector<string> &);
namespace defs {
// A lexical lookup table is private to a definition. The shared interner keys on
// complete descriptors including dependency IDs, never on names across scopes.
struct TypeTable {
    Json &types;
    std::map<string, string> ids;
};
class Writer {
    TypeTable &table;
    VulStaticBundleLib bundles;
    vulgeneric::PackedLayout layout;
    std::map<string, string> references;
public:
    Writer(TypeTable &table, const VulStaticBundleLib &globals, const VulStaticBundleLib &local = {})
        : table(table), bundles(mergeStaticBundleLibs(globals, local)), layout(bundles) {}
    string ref(const VulStaticTypeSignature &sig);
    Json bindings(const VulBindings &b);
    Json scope(const VulStaticBundleLib &decls, const VulStaticConfigLib &constants,
               const std::set<string> &booleans, const vector<string> &helpers);
};
Json captureObjects(Writer &, const Instance &);
Json captureLogic(Writer &, const Instance &, bool sim);
} // namespace defs
} // namespace vulir::statics
