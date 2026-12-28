#include "specialize.hpp"
#include "array_aliases.hpp"
#include <optional>

namespace vulgeneric {
void canonicalizePorts(VulBoundModule &module, const VulStaticBundleLib &globals) {
    map<string, string> aliases;
    std::optional<ArrayAliases> arrays;
    for (const auto &b : globals) {
        if (!b.is_alias) continue;
        if (b.members.at(0).dims.empty()) aliases[b.name] = b.members.front().type.toString();
        else {
            if (!arrays) arrays.emplace(globals);
            const auto &target = arrays->canonical(b.name);
            if (target != b.name) aliases[b.name] = target;
        }
    }
    for (const auto &b : module.bundles)
        if (b.kind == "alias" && (!b.dims || b.dims->empty()))
            aliases[b.attrs.at("name")] = b.attrs.at("type");
    auto resolve = [&](string &spelling) {
        size_t n = 0;
        while (aliases.contains(spelling)) {
            if (++n > aliases.size()) throw VulException("E_CYCLE: recursive type alias " + spelling);
            spelling = aliases.at(spelling);
        }
    };
    auto transaction = [&](auto &port) {
        for (auto &field : port.fields) resolve(field.type);
    };
    for (auto &port : module.requests) transaction(port);
    for (auto &port : module.services) transaction(port);
    for (auto &use : module.child_service_uses) transaction(use.signature);
    for (auto &query : module.queries) resolve(query.ret_type);
    for (auto &use : module.child_query_uses) resolve(use.ret_type);
    for (auto &port : module.async_ports) resolve(port.type);
    for (auto &queue : module.async_queues) resolve(queue.type);
}
} // namespace vulgeneric
