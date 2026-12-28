#include "validation.hpp"
#include "type.h"
#include <bit>

namespace vulir::statics::defs {
int64_t numeric(const Json &n) {
    return n.at("kind") == "bool" ? n.at("value").get<bool>() : std::stoll(str(n.at("value")));
}

void validateTypes(const Json &types) {
    std::set<string> unique;
    for (size_t i = 0; i < types.size(); ++i) {
        const auto &t = types.at(i);
        const string name = t.at("name"), path = "/types/" + std::to_string(i);
        require(unique.insert(t.dump()).second, path, "Duplicate type descriptor");
        uint32_t bits = 0;
        bool sign = false;
        std::set<string> names;
        auto member = [&](const Json &m, const char *field, const string &where) {
            auto n = staticIndex<'T'>(m.at(field));
            require(n < i, where + "/" + field, "Expected an earlier layout dependency", ErrorCode::IR_ID);
            const auto &dep = types.at(n);
            auto length = count(m.at("dims"),where + "/dims");
            auto width = dep.at("bits").get<uint32_t>();
            require(width && length <= (UINT32_MAX - bits) / width, where, "Packed type width overflow");
            bits += width * length;
            return dep.at("signed").get<bool>();
        };
        const auto &kind = t.at("kind");
        if (kind == "int") {
            bits = t.at("bits");
            require(name == "Int<" + std::to_string(bits) + ">", path + "/name", "Int width mismatch");
        } else if (kind == "scalar") {
            require(isBasicVulType(name), path + "/name", "Unknown primitive type");
            sign = name != "bool" && !name.starts_with("uint") && !name.starts_with("unsigned");
            bits = nativeIntegerWidth(name);
            if (!bits) bits = std::stoul(name.substr(sign ? 3 : 4));
        } else if (kind == "alias") sign = member(t,"base",path);
        else if (kind == "struct") {
            for (auto &[index,m] : t.at("members").items()) {
                string where = path + "/members/" + index;
                require(names.insert(str(m.at("name"))).second, where + "/name", "Duplicate member");
                require(m.at("bitOffset") == bits, where + "/bitOffset", "Unexpected packed offset");
                member(m,"type",where);
            }
        } else {
            uint64_t next = 0;
            for (auto &[index,m] : t.at("items").items()) {
                string where = path + "/items/" + index;
                require(names.insert(str(m.at("name"))).second, where + "/name", "Duplicate enum item");
                uint64_t value = std::stoll(str(m.at("value")));
                require(m.at("explicit") == true || value == next, where + "/value", "Wrong implicit enum value");
                bits = std::max<uint32_t>(bits, std::bit_width(value | 1));
                next = value + 1;
            }
        }
        require(bits && bits == t.at("bits"), path + "/bits", "Packed width mismatch");
        require(sign == t.at("signed"), path + "/signed", "Packed signedness mismatch");
    }
}

const Json &Scope::resolve(const Json &ref, const string &path) const {
    const auto &t = types.at(staticIndex<'T'>(ref));
    if (t.at("kind") != "int" && t.at("kind") != "scalar") {
        auto it = visible.find(str(t.at("name")));
        require(it != visible.end() && it->second == str(ref), path, "Type outside its scope", ErrorCode::IR_SCOPE);
    }
    used.insert(str(ref));
    return t;
}

const Json &Scope::base(const Json &type, bool rejectArrays, const string &path) const {
    auto *t = &type;
    while (t->at("kind") == "alias") {
        if (rejectArrays) require(t->at("dims").empty(), path, "Array type is not allowed here");
        t = &types.at(staticIndex<'T'>(t->at("base")));
    }
    return *t;
}

void Scope::declare(const Json &scope, const string &path) {
    std::set<string> names;
    for (auto &[index,id] : scope.at("types").items()) {
        const auto &t = types.at(staticIndex<'T'>(id));
        const string name = t.at("name"), where = path + "/types/" + index;
        require(t.at("kind") != "int" && t.at("kind") != "scalar" && names.insert(name).second,
                where, "Expected a unique named declaration");
        visible[name] = str(id);
        used.insert(str(id));
        string basePath = "/types/" + std::to_string(staticIndex<'T'>(id));
        if (t.contains("base")) resolve(t.at("base"),basePath + "/base");
        if (t.contains("members"))
            for (auto &[k,m] : t.at("members").items()) resolve(m.at("type"),basePath + "/members/" + k + "/type");
    }
}

void validateBindings(const Json &def, const Scope &scope, const string &path) {
    std::set<string> names;
    const auto &config = def.at("connectionConfig"), &constants = def.at("scope").at("constants");
    auto check = [&](const string &name, int64_t n) {
        require(config.contains(name) && config.at(name) == std::to_string(n),
                path + "/connectionConfig/" + name, "Configuration disagrees with bound value");
    };
    for (auto &[name,n] : constants.items()) check(name,numeric(n));
    for (auto &[i,b] : def.at("bindings").items()) {
        const auto &v = b.at("value");
        string name = b.at("name"), where = path + "/bindings/" + i;
        require(names.insert(name).second, where + "/name", "Duplicate binding");
        if (v.at("kind") == "type") {
            require(b.at("role") != "derived", where + "/role", "Invalid type binding role");
            scope.resolve(v.at("type"),where + "/value/type");
        } else if (v.at("kind") == "option") {
            require(b.at("role") == "parameter" && constants.contains(name), where, "Missing numeric option");
            const auto &choice = str(v.at("value"));
            if (constants.contains(choice))
                require(constants.at(name) == constants.at(choice),where,"Wrong numeric option");
        } else {
            check(name,numeric(v));
            if (constants.contains(name)) require(constants.at(name) == v, where, "Constant disagrees with binding");
        }
    }
}
} // namespace vulir::statics::defs
