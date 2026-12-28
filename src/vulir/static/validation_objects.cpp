#include "validation.hpp"
#include <bit>

namespace vulir::statics::defs {
Fields validateObjects(const Scope &scope, const Json &objects, const string &path) {
    Fields names;
    for (auto &[i,o] : objects.items()) {
        const string kind = o.at("kind"), where = path + "/" + i;
        require(names.emplace(str(o.at("name")),&o).second, where + "/name", "Duplicate resource");
        auto n = [&](const char *key) { return o.at(key).get<uint64_t>(); };
        auto signedCount = [&](const char *key) {
            require(n(key) <= INT32_MAX, where + "/" + key, "Exceeds signed 32-bit range");
        };
        for (auto key : {"type","element","key","value"})
            if (o.contains(key)) scope.resolve(o.at(key),where + "/" + key);
        if (kind == "register") {
            const auto &type = scope.resolve(o.at("type"),where + "/type");
            uint64_t capacity = type.at("bits");
            for (auto dim : o.at("dims").get<vector<uint32_t>>()) {
                require(dim && capacity <= UINT64_MAX / dim, where + "/dims", "Register capacity overflow");
                capacity *= dim;
            }
            string role = o.at("role");
            if (role != "ordinary") {
                scope.base(type,true,where + "/type");
                require(o.at("dims").empty() && n("ports") < 64 && (!role.starts_with("output") || n("ports") == 1),
                        where, "Invalid pipeline register shape", ErrorCode::IR_PIPE);
                if (role.ends_with("Valid"))
                    require(type.at("name") == "bool", where + "/type", "Expected bool for pipeline valid");
            }
        } else if (kind == "bram" || kind == "rom") {
            require(n("depth") > 1 && n("addressBits") == std::bit_width(n("depth") - 1),
                    where + "/addressBits", "Wrong address width or invalid memory depth");
            if (kind == "bram" && o.at("mode") == "1rw")
                require(n("readPorts") == 1 && n("writePorts") == 1, where, "BRAM 1rw expects one shared port");
        } else if (kind == "asyncQueue") {
            signedCount("depth");
            require(n("enqWidth") <= 255 && n("deqWidth") <= 255, where, "Invalid asynchronous queue width");
        } else if (kind == "linkedList") {
            signedCount("depth");
            auto reads = n("headReads") + n("tailReads"), writes = n("headWrites") + n("tailWrites");
            require(reads && reads <= INT32_MAX && writes && writes <= INT32_MAX, where, "Invalid linked list ports");
        } else if (kind == "idPool") {
            for (auto key : {"size","allocPorts","freePorts"}) signedCount(key);
        } else if (o.contains("key")) {
            signedCount("readPorts");
            signedCount("writePorts");
            require(o.contains("value") == (kind == "map" || kind == "priorityMap"), where + "/value",
                    "Only map and priorityMap require a value");
            const auto &hash = o.contains("hash") ? o.at("hash").at("type") : o.at("key");
            string hp = where + (o.contains("hash") ? "/hash/type" : "/key");
            const auto &base = scope.base(scope.resolve(hash,hp),true,hp);
            require(base.at("kind") == "scalar" || base.at("kind") == "int", hp, "Expected an integer hash");
            if (kind == "set" || kind == "map")
                require(n("sets") * n("ways") <= INT32_MAX, where, "Set capacity overflow");
            else {
                signedCount("depth");
                require(n("priorityBits") <= base.at("bits").get<uint32_t>(), where + "/priorityBits",
                        "Priority width exceeds hash width");
            }
        }
    }
    return names;
}
} // namespace vulir::statics::defs
