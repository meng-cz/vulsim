#pragma once

#include "ports.hpp"
#include <json/json.hpp>
#include <set>

namespace vulir::statics {
inline nlohmann::json svPins(const nlohmann::json &spec) {
    using Json = nlohmann::json;
    Json pins = Json::array();
    std::set<string> seen;
    auto add = [&](const string &name, uint32_t width, bool input, uint32_t count = 0) {
        if (!seen.insert(name).second) throw VulException("E_INTERFACE: duplicate ABI pin " + name);
        pins.push_back({{"name",name}, {"input",input}, {"width",width}, {"count",count}});
    };
    add("clk", 1, true);
    add("rstn", 1, true);
    for (bool service : {false,true}) {
        for (const auto &transaction : spec.at(service ? "services" : "requests")) {
            const auto name = transaction.at("name").get<string>();
            const auto &shape = transaction.at("dimensions");
            uint32_t count = shape.empty() ? 0 : 1;
            for (auto &d : shape) {
                const auto dim = d.get<uint64_t>();
                if (!dim || dim > UINT32_MAX / count)
                    throw VulException("E_INTERFACE: invalid dimensions of " + name);
                count *= dim;
            }
            add(reqservVldPort(name), 1, service, count);
            if (transaction.at("handshake").get<bool>()) add(reqservRdyPort(name), 1, !service, count);
            for (const auto &arg : transaction.at("arguments"))
                add(reqservArgPort(name, arg.at("name").get<string>()), arg.at("width").get<uint32_t>(),
                    service == (arg.at("direction") == "ARG"), count);
        }
    }
    for (const auto &query : spec.at("queries"))
        add(queryPort(query.at("name").get<string>()), query.at("width").get<uint32_t>(), false);
    for (const auto &port : spec.at("async_ports")) {
        auto name = port.at("name").get<string>();
        if (!port.contains("element_width") || !port.at("width").get<uint32_t>())
            throw VulException("E_BIND: unresolved ASYNC pin " + name);
        for (const auto &pin : asyncPins(port.at("direction") == "enq", port.at("width").get<uint32_t>(),
                                         port.at("element_width").get<uint32_t>()))
            add(asyncPortBase(name) + pin.name, pin.width, pin.input);
    }
    return pins;
}

} // namespace vulir::statics
