#include "declaration.hpp"
#include "kinds.hpp"
#include "errormsg.hpp"
#include "stringop.hpp"

#include <algorithm>
#include <cctype>

namespace vulir {
Declaration lowerBody(const Node &node, const SourceInfo &source) {
    Declaration result;
    result.id = node.id;
    result.name = byName(node.kind).spelling;
    if (auto it = source.declarations.find(node.id); it != source.declarations.end())
        result.pos = it->second;
    result.has_body = group(node.kind) || node.kind == "struct" || node.kind == "enum";
    for (const auto *code : {&node.body, &node.reset, &node.init}) {
        if (!*code) continue;
        result.has_body = true;
        if (!(*code)->text.empty()) result.body = stringop::split((*code)->text, '\n');
        if (auto it = source.code.find(node.id); it != source.code.end()) result.body_pos = it->second;
        result.body_pos.resize(result.body.size(), {-1, -1});
    }
    return result;
}

namespace {
struct Lowering {
    const SourceInfo &source;
    SourceRef owner;
    std::size_t next = 0;

    Declaration lower(const Node &node) {
        const auto &kind = byName(node.kind);
        auto result = lowerBody(node, source);
        result.order = next++;
        result.source = {owner.sourceKey,owner.unitId,node.id};
        if (node.kind == "connect") {
            result.name += '_';
            for (unsigned char c : node.attrs.at("mode")) result.name += std::toupper(c);
        }
        if (!connection(node.kind) && node.kind != "instance") {
            auto &args = result.args;
            for (const auto &key : kind.prefix) {
                if (auto it = node.attrs.find(key); it != node.attrs.end()) args.push_back(it->second);
                else if (node.kind == "pipeline") args.emplace_back();
            }
            if (node.debug) args.emplace_back(*node.debug ? "true" : "false");
            if (node.handshake) args.emplace_back(*node.handshake ? "handshake=true" : "handshake=false");
            for (const auto &[key, value] : node.attrs)
                if (std::find(kind.prefix.begin(), kind.prefix.end(), key) == kind.prefix.end())
                    args.push_back(key + "=" + value);
            args.insert(args.end(), node.items.begin(), node.items.end());
        }
        lowerFields(node, result);
        for (auto &symbol : declaredNames(node))
            if (symbol.port) result.portNames.push_back(std::move(symbol.name));
        for (auto &item : node.endpoints) result.endpoints.push_back(lower(item));
        for (auto &item : node.states) result.states.push_back(lower(item));
        for (auto &item : node.decls) result.nested.push_back(lower(item));
        return result;
    }
};
} // namespace

vector<Declaration> lowerDeclarations(UnitView input, std::span<const Node> nodes) {
    Lowering lowering{input.source(),{input.sourceKey,input.unit.id,{}}};
    vector<Declaration> result;
    result.reserve(nodes.size());
    for (auto &node : nodes) result.push_back(lowering.lower(node));
    return result;
}

vector<Declaration> lowerActuals(const vector<Binding> &actuals, const string &id, const SourceInfo &source) {
    vector<Declaration> result;
    const auto &positions = source.actuals;
    for (auto &arg : actuals) {
        const auto index = result.size();
        auto &item = result.emplace_back();
        item.id = id + "/actuals/" + std::to_string(index);
        item.order = index;
        if (index < positions.size()) item.pos = positions[index];
        item.name = arg.form == "int" ? "PARAMETER" : byName(arg.form + "_parameter").spelling;
        item.args = {arg.name, arg.value};
        if (arg.form == "option") item.args.push_back(arg.value);
    }
    return result;
}
} // namespace vulir
