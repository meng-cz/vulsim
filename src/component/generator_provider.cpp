#include "generator.hpp"
#include "configexpr.hpp"
#include "configlib.h"

#include <algorithm>
#include <cctype>

namespace vulcomponent {
namespace {

std::string targetField(const BuildTarget &t, std::string_view name) {
    if (name == "vendor") return t.vendor;
    if (name == "family") return t.family;
    if (name == "backend") return t.backend;
    if (name == "route") return t.route;
    throw VulException("E_PROVIDER: unknown target property " + std::string(name));
}

// Resolve target properties and symbolic comparisons before passing all
// arithmetic, logical operators and precedence to the VUL constant evaluator.
// A name literal is accepted only as an operand of a string comparison.
class ConditionParser {
    const BuildTarget &target;
    const Json &request;
    const std::string &input;
    size_t pos = 0;

    void skipSpaces() {
        while (pos < input.size() && std::isspace(static_cast<unsigned char>(input[pos]))) ++pos;
    }

    bool take(std::string_view token) {
        skipSpaces();
        if (input.compare(pos, token.size(), token)) return false;
        pos += token.size();
        return true;
    }

    std::string word() {
        skipSpaces();
        auto begin = pos;
        while (pos < input.size() && (std::isalnum(static_cast<unsigned char>(input[pos])) ||
                                     input[pos] == '_')) ++pos;
        if (begin == pos) throw VulException("E_PROVIDER: expected identifier in " + input);
        return input.substr(begin, pos - begin);
    }

    std::string literal() {
        skipSpaces();
        if (pos == input.size() || (input[pos] != '"' && input[pos] != '\'')) return word();
        char quote = input[pos++];
        const auto end = input.find(quote, pos);
        if (end == std::string::npos)
            throw VulException("E_PROVIDER: unterminated string in " + input);
        auto value = input.substr(pos, end - pos);
        pos = end + 1;
        return value;
    }

    char compare(const std::string &value) {
        const bool equal = take("==");
        if (!equal && !take("!=")) throw VulException("E_PROVIDER: string comparison expected in " + input);
        return (value == literal()) == equal ? '1' : '0';
    }

public:
    ConditionParser(const BuildTarget &t, const Json &r, const std::string &s)
        : target(t), request(r), input(s) {}

    int64_t evaluate() {
        VulStaticConfigLib values;
        for (const char *group : {"parameters", "derived"}) {
            if (!request.contains(group)) continue;
            for (const auto &[name, value] : request.at(group).items()) {
                if (value.is_boolean()) values[name] = value.get<bool>();
                else if (value.is_number_integer()) values[name] = value.get<int64_t>();
            }
        }
        std::string expr;
        while (pos < input.size()) {
            if (!std::isalnum(static_cast<unsigned char>(input[pos])) && input[pos] != '_') {
                expr += input[pos++];
                continue;
            }
            const auto name = word();
            if (name == "target" && take(".")) {
                const auto field = word();
                expr += field == "release" ? (target.release ? '1' : '0') : compare(targetField(target, field));
            } else if (name == "bitwidth" && take("(")) {
                const auto type = word();
                if (!take(")")) throw VulException("E_PROVIDER: malformed bitwidth() in " + input);
                expr += request.at("types").at(type).at("width").dump();
            } else if (request.contains("types") && request.at("types").contains(name) && take(".")) {
                const auto &type = request.at("types").at(name);
                const auto field = word();
                if (field == "width" || field == "signed") expr += type.at(field).dump();
                else if (field == "name" || field == "kind") expr += compare(type.at(field).get<std::string>());
                else throw VulException("E_PROVIDER: unknown type property " + field);
            } else if (request.contains("options") && request.at("options").contains(name)) {
                expr += compare(request.at("options").at(name).get<std::string>());
            } else {
                expr += name;
            }
        }
        return calculateConstexprValue(expr, values);
    }
};

} // namespace

std::int64_t providerValue(const std::string &expression, const BuildTarget &target, const Json &request) {
    try {
        return ConditionParser(target, request, expression).evaluate();
    } catch (const std::exception &error) {
        throw VulException("E_PROVIDER: invalid expression " + expression + ": " + error.what());
    }
}

const Implementation &selectProvider(const Package &pkg, const BuildTarget &target,
    const Json &request, const std::string &instance, Json *explain) {
    const bool sim = target.backend == "sim";
    if (!sim && target.backend != "rtl")
        throw VulException("E_PROVIDER: unsupported target " + target.backend);
    const auto &rules = sim ? pkg.simulation : pkg.rtl;
    const auto &other = sim ? pkg.rtl : pkg.simulation;
    const Implementation *selected = nullptr;
    std::string reasons;
    if (explain) *explain = Json::array();
    auto record = [&](const Implementation &rule, bool match, const std::string &reason) {
        if (explain)
            explain->push_back({{"id", rule.id}, {"kind", rule.kind}, {"matched", match},
                {"selected", &rule == selected}, {"reason", reason}});
        if (!match && !selected) reasons += "\n  " + rule.id + ": " + reason;
    };
    for (const auto &rule : rules) {
        if (selected) {
            if (!explain) break;
            record(rule, false, "earlier rule " + selected->id + " selected");
            continue;
        }
        bool match = true;
        std::string reason;
        for (const auto &condition : rule.when) {
            if (!request.at("parameters").contains(condition.parameter))
                throw VulException("E_PROVIDER: Unknown component PARAMETER " + condition.parameter);
            auto value = request.at("parameters").at(condition.parameter).get<int64_t>();
            if (!condition.matches(value)) {
                match = false;
                reason = condition.parameter + " " + condition.op + " " + std::to_string(condition.value);
                break;
            }
        }
        if (!rule.when_expr.empty()) {
            match = providerValue(rule.when_expr, target, request) != 0;
            reason = rule.when_expr;
        }
        if (match) selected = &rule;
        record(rule, match, match ? "first matching rule" : "false: " + reason);
    }
    if (!selected || explain) {
        for (const auto &rule : other)
            if (std::none_of(rules.begin(), rules.end(), [&](const auto &r) { return r.id == rule.id; }))
                record(rule, false, "backend excludes " + target.backend);
    }
    if (selected) return *selected;
    const std::string prefix = "E_PROVIDER: Component " + pkg.module;
    if (!sim && rules.empty())
        throw VulException(prefix + " has no RTL implementation at " + instance + reasons);
    std::string values;
    if (request.contains("parameters")) {
        for (const auto &[name, value] : request.at("parameters").items()) {
            if (!values.empty()) values += ", ";
            values += name + "=" + value.dump();
        }
    }
    throw VulException(prefix + " has no matching " + (sim ? "simulation" : "RTL") +
                       " implementation at " + instance + " (" + values + ")" + reasons);
}
} // namespace vulcomponent
