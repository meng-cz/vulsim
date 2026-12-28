#pragma once

#include "bridge.hpp"
#include "validation.hpp"

namespace vulir::statics::defs {
inline constexpr std::string_view roles[] = {"ordinary", "input", "output", "inputValid", "outputValid"};
inline constexpr std::string_view policies[] = {"fifo", "lru", "mru"};

using Instance = VulStaticModuleInstance;
using Dims = vector<ConfigRealValue>;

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
