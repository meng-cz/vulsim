#pragma once

#include "bridge.hpp"

namespace vulir::statics::defs {
struct Reader {
    const Json &root;
    const Json &type(const Json &ref) const { return root.at("types").at(staticIndex<'T'>(ref)); }
    VulStaticTypeSignature sig(const Json &ref) const;
    void scope(const Json &, VulStaticBundleLib &, VulStaticConfigLib &, std::set<string> &, vector<string> &) const;
    void bindings(const Json &, VulBindings &) const;
};

void assembleObjects(const Reader &, const Json &, Instance &, const VulStaticBundleLib &);
void assembleLogic(const Reader &, const Json &, Instance &, const VulStaticBundleLib &);
} // namespace vulir::statics::defs
