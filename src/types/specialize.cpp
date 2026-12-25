#include "specialize.hpp"
#include "configexpr.hpp"
#include "project.h"
#include "type.h"
#include "layout.hpp"
#include "stringop.hpp"
#include "vulir/arguments.hpp"
#include "vulir/location_error.hpp"
#include "elaboration/module_handlers.hpp"

#include <cctype>
#include <sstream>

namespace vulgeneric {
using vulir::Declaration;
using stringop::trim;

namespace {
const map<string, string> kinds{
    {"PARAMETER", "int"}, {"BOOL_PARAMETER", "bool"},
    {"TYPE_PARAMETER", "type"}, {"OPTION_PARAMETER", "option"}
};

bool isConstant(const string &kind) {
    return kind == "CONFIG" || kind == "DERIVED" || kind == "EXPORT_VALUE";
}

string location(const VCPPModuleContext &context, const Declaration &entry) {
    auto loc = context.toDebugLoc(entry.pos);
    return loc.file + ":" + std::to_string(loc.line) + ":" + std::to_string(loc.column);
}

bool booleanResult(const config_parser::ASTNode &node, const vector<config_parser::Token> &tokens,
                   const std::set<string> &booleans, const std::set<string> &boolean_calls,
                   const config_parser::Lookup &lookup) {
    using namespace config_parser;
    switch (node.type) {
        case NodeType::Identifier: return booleans.contains(node.name) || boolean_calls.contains(node.name);
        case NodeType::Number:
            for (const auto &token : tokens)
                if (token.pos == node.pos) return token.text == "true" || token.text == "false";
            return false;
        case NodeType::UnaryOp: return node.op == TokenType::LNot;
        case NodeType::Conditional: {
            // Only the selected branch has been evaluated. Avoid forcing
            // a dependency on symbols in the other branch for kind checks.
            string error;
            uint32_t pos = 0;
            auto selected = evaluateConfigValueExpression(*node.cond, pos, error, lookup);
            return booleanResult(*(selected ? node.then_branch : node.else_branch), tokens, booleans, boolean_calls, lookup);
        }
        case NodeType::BinaryOp:
            return (node.op >= TokenType::Lt && node.op <= TokenType::Neq) ||
                   node.op == TokenType::LAnd || node.op == TokenType::LOr;
    }
    return false;
}

ConfigRealValue evaluateNumber(const string &raw, const string &expr, const config_parser::Lookup &lookup,
                               const std::set<string> &booleans, const std::set<string> &boolean_calls,
                               bool *boolean, bool syntax_only) {
    string error;
    uint32_t pos = 0;
    auto tokens = config_parser::tokenizeConfigValueExpression(expr, pos, error);
    auto fail = [&]() {
        throw VulException((error.starts_with("E_") ? "" : "E_CONSTRAINT: ") + error + ": " + raw);
    };
    if (!tokens) fail();
    auto syntax = config_parser::parseConfigValueExpression(*tokens, pos, error);
    if (!syntax) fail();
    if (syntax_only) return 0;
    auto value = config_parser::evaluateConfigValueExpression(*syntax, pos, error, lookup);
    if (!error.empty()) fail();
    if (boolean) *boolean = booleanResult(*syntax, *tokens, booleans, boolean_calls, lookup);
    return value;
}

// A resolver is confined to a single declaration scope. Value, type and
// export dependencies share one DFS stack, so cycles across kinds are visible.
class Resolver {
    VCPPModuleContext &context;
    const VulBindingContext &request;
    VulBoundModule &module;
    VulBindings &bound;
    const Scope scope;
    PackedLayout layout;
    VulStaticConfigLib values;
    std::set<string> booleans;
    std::set<string> option_literals;
    map<string, string> types;
    map<string, Declaration> declarations, aliases, children;
    map<string, VulBindings> child_specs;
    map<string, VulTempInstance> instances;
    string pending_selection;
    vector<string> stack;
    vector<Declaration> constraints, bundles;
    vector<string> child_order;
    std::set<string> resolved;
    VulBindingRecord *record = nullptr;

    // The lookup callback runs lazily, so an untaken branch produces no
    // dependency. A nested declaration receives its own record until return.
    class Recording {
        VulBindingRecord *&current;
        VulBindingRecord *previous;
    public:
        Recording(VulBindingRecord *&slot, VulBindingRecord *next)
            : current(slot), previous(slot) { current = next; }
        ~Recording() { current = previous; }
    };

    void fillRecord(VulBindingRecord &result, const char *origin, const string &expression,
                    const Declaration *entry) {
        result.origin = origin;
        result.expression = expression;
        if (entry) {
            auto loc = context.toDebugLoc(entry->pos);
            result.file = loc.file;
            result.line = loc.line;
            result.column = loc.column;
        } else result.file = "<command line>";
    }

    VulBindingRecord *beginRecord(std::shared_ptr<VulBindingTrace> &trace, const string &name,
                                  const char *origin, const string &expression, const Declaration *entry = nullptr) {
        if (!request.trace) return nullptr;
        if (!trace) trace = std::make_shared<VulBindingTrace>();
        auto &result = (*trace)[name];
        fillRecord(result,origin,expression,entry);
        return &result;
    }

    ConfigRealValue readValue(const string &id, ConfigRealValue value, bool boolean) {
        if (record) {
            if (boolean) record->dependencies[id] = bool(value);
            else if (bound.options.contains(id)) record->dependencies[id] = bound.options.at(id);
            else if (option_literals.contains(id)) record->dependencies[id] = id;
            else record->dependencies[id] = value;
        }
        return value;
    }

    class Visit {
        vector<string> &stack;
    public:
        Visit(vector<string> &s, const string &name) : stack(s) {
            if (auto start = std::find(s.begin(), s.end(), name); start != s.end()) {
                string cycle;
                for (auto it = start; it != s.end(); ++it) cycle += *it + " -> ";
                throw VulException("E_CYCLE: " + cycle + name);
            }
            s.push_back(name);
        }
        ~Visit() { stack.pop_back(); }
    };

    // CLI inputs form a small dependency graph. Resolve them in the caller's
    // lexical scope first (N=N+1 forwards a parent N), then look up siblings.
    // Pass this scope only through the input expression, never into ordinary
    // declarations or another child reached through TYPEOF/VALUEOF.
    struct Inputs {
        const VulArgumentExpressions &expressions;
        VulArguments result;
        VulStaticConfigLib symbols;
        VulStaticConfigLib coordinate_axes;
    };

    void input(Inputs &inputs, const string &id) {
        auto &result = inputs.result;
        if (result.values.contains(id) || result.types.contains(id) || result.options.contains(id)) return;
        Visit visit(stack, "--" + id);
        const auto &[kind, expression, choices] = inputs.expressions.at(id);
        Recording trace(record,beginRecord(result.trace,id,"cli",expression));
        VulErrorContextGuard guard("binding command line " + id + "=" + expression);
        if (kind == VulArgumentExpression::Type) {
            result.types[id] = type(expression, &inputs);
        } else if (kind == VulArgumentExpression::Option) {
            auto value = trim(expression);
            if (declarations.contains(value)) resolve(value);
            result.options[id] = bound.options.contains(value) ? bound.options.at(value) : value;
            if (record && bound.options.contains(value)) record->dependencies[value] = result.options.at(id);
            if (!choices.empty() && std::find(choices.begin(), choices.end(), result.options.at(id)) == choices.end())
                throw VulException("E_ARG: invalid OPTION(" + id + ")=" + result.options.at(id));
        } else {
            bool boolean = false;
            result.values[id] = number(expression, &boolean, false, &inputs);
            if (boolean) result.booleans.insert(id);
        }
    }

    string intrinsic(const string &name, const string &args, bool *boolean = nullptr, Inputs *inputs = nullptr) {
        auto fields = splitTopLevelCsv(args);
        if (name == "bitwidth" && fields.size() == 1) {
            auto sig = parseTypeSignature(type(fields[0], inputs), values);
            auto width = layout.type(sig).width;
            if (record) record->dependencies[name + "(" + args + ")"] = int64_t(width);
            return std::to_string(width);
        }
        if ((name == "TYPEOF" || name == "VALUEOF") && fields.size() == 2) {
            const auto &spec = child(fields.front());
            const auto &id = fields.back();
            if (name == "TYPEOF" && spec.exported_types.contains(id)) {
                if (record) record->dependencies[name + "(" + args + ")"] = spec.exported_types.at(id);
                return spec.exported_types.at(id);
            }
            if (name == "VALUEOF" && spec.exported_values.contains(id)) {
                if (boolean) *boolean = spec.booleans.contains(id);
                if (record) readValue(name + "(" + args + ")",spec.exported_values.at(id),spec.booleans.contains(id));
                return std::to_string(spec.exported_values.at(id));
            }
            throw VulException("E_BIND: " + fields.front() + " has no public " + name + " export '" + id + "'");
        }
        throw VulException("E_ARG: invalid " + name + "(" + args + ")");
    }

    // Recognize only the three compiler intrinsics at identifier boundaries.
    // Ordinary identifiers, member names, strings and character literals are
    // untouched. Type parameters are lowered as true aliases, never text.
    using DeferredCalls = map<string, pair<string, string>>;
    string expand(const string &s, bool syntax_only = false, DeferredCalls *deferred = nullptr) {
        if (s.find("TYPEOF") == string::npos && s.find("VALUEOF") == string::npos &&
            s.find("bitwidth") == string::npos) return s;
        string out;
        size_t last = 0;
        for (size_t i = 0; i < s.size();) {
            const char c = s[i++];
            if (c == '"' || c == '\'') {
                while (i < s.size()) {
                    if (s[i] == '\\') i += 2;
                    else if (s[i++] == c) break;
                }
                continue;
            }
            if (!std::isalpha(static_cast<unsigned char>(c)) && c != '_') continue;
            const auto begin = i - 1;
            while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_')) ++i;
            const auto name = s.substr(begin, i - begin);
            if (name != "VALUEOF" && name != "TYPEOF" && name != "bitwidth") continue;
            if ((begin && s[begin-1] == '.') ||
                (begin > 1 && (s.compare(begin-2, 2, "::") == 0 || s.compare(begin-2, 2, "->") == 0))) continue;
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            if (i == s.size() || s[i] != '(') continue;
            const auto open = ++i;
            size_t depth = 1;
            while (i < s.size() && depth) {
                if (s[i] == '(') ++depth;
                if (s[i] == ')') --depth;
                ++i;
            }
            if (depth) throw VulException("E_ARG: unterminated " + name + " in " + s);
            out.append(s, last, begin - last);
            auto args = s.substr(open, i - open - 1);
            if (syntax_only || deferred) {
                auto fields = splitTopLevelCsv(args);
                if (fields.size() != (name == "bitwidth" ? 1 : 2) ||
                    fields.front().empty() || (fields.size() == 2 && !isValidIdentifier(fields.back())))
                    throw VulException("E_ARG: malformed " + name + "(" + args + ")");
                if (deferred && name == "TYPEOF")
                    throw VulException("E_ARG: TYPEOF cannot be used as a number");
                if (name == "bitwidth") typeSyntax(fields.front());
                else {
                    auto &path = fields.front();
                    auto pos = path.find('[');
                    if (!isValidIdentifier(trim(path.substr(0, pos))))
                        throw VulException("E_ARG: malformed child export " + path);
                    while (pos != string::npos) {
                        auto end = path.find(']', pos + 1);
                        if (path[pos] != '[' || end == string::npos)
                            throw VulException("E_ARG: malformed child export " + path);
                        auto index = trim(path.substr(pos + 1, end - pos - 1));
                        if (index != "*") number(index, nullptr, true);
                        pos = path.find_first_not_of(" \t\n\r", end + 1);
                    }
                }
                if (deferred) {
                    // The numeric evaluator resolves a call only when its
                    // branch is visited (short-circuit &&, || and ?:).
                    auto id = "__vul_expr_" + std::to_string(begin);
                    while (s.find(id) != string::npos) id += '_';
                    deferred->emplace(id, std::pair{name, std::move(args)});
                    out += ' ' + id + ' ';
                } else out += name == "TYPEOF" ? "uint32_t" : "1";
            } else if (name == "VALUEOF") out += "(" + intrinsic(name, args) + ")";
            else out += intrinsic(name, args);
            last = i;
        }
        return out + s.substr(last);
    }

    ConfigRealValue number(const string &raw, bool *boolean = nullptr, bool syntax_only = false,
                           Inputs *inputs = nullptr) {
        DeferredCalls calls;
        std::set<string> boolean_calls;
        auto expr = expand(raw, syntax_only, &calls);
        auto lookup = [&](const string &name) -> ConfigRealValue {
            if (auto it = calls.find(name); it != calls.end()) {
                bool is_bool = false;
                auto result = intrinsic(it->second.first, it->second.second, &is_bool, inputs);
                if (is_bool) boolean_calls.insert(name);
                return std::stoll(result);
            }
            if (declarations.contains(name)) resolve(name);
            auto found = values.find(name);
            if (found == values.end() && inputs && inputs->coordinate_axes.contains(name)) {
                const auto axis = inputs->coordinate_axes.at(name);
                if (!request.override_indices)
                    throw VulException("E_BIND: reading COORD-bound " + name + " requires a concrete --instance");
                if (axis < 0 || axis >= static_cast<ConfigRealValue>(request.override_indices->size()))
                    throw VulException("E_BIND: COORD dimension out of range for " + name);
                return readValue(name,request.override_indices->at(axis),false);
            }
            if (found == values.end() && inputs && inputs->expressions.contains(name) &&
                inputs->expressions.at(name).kind == VulArgumentExpression::Value) {
                input(*inputs, name);
                if (inputs->result.booleans.contains(name)) boolean_calls.insert(name);
                return readValue(name,inputs->result.values.at(name),inputs->result.booleans.contains(name));
            }
            if (found == values.end() && inputs && inputs->symbols.contains(name)) {
                if (record) record->dependencies[name] = inputs->result.options.contains(name)
                    ? inputs->result.options.at(name) : name;
                return inputs->symbols.at(name);
            }
            if (found == values.end())
                throw VulException("E_CONSTRAINT: Undefined config identifier: " + name + ": " + expr);
            return readValue(name,found->second,booleans.contains(name));
        };
        return evaluateNumber(raw, expr, lookup, booleans, boolean_calls, boolean, syntax_only);
    }

    string type(const string &raw, Inputs *inputs = nullptr) {
        auto spelling = trim(raw);
        if (spelling.starts_with("Int<") && spelling.ends_with(">")) {
            auto width = number(spelling.substr(4, spelling.size() - 5), nullptr, false, inputs);
            if (width <= 0 || width > UINT32_MAX)
                throw VulException("E_CONSTRAINT: invalid packed width in " + spelling);
            return "Int<" + std::to_string(width) + ">";
        }
        spelling = trim(expand(spelling));
        if (spelling.starts_with("Int<") && spelling.ends_with(">")) return type(spelling, inputs);
        if (declarations.contains(spelling)) resolve(spelling);
        if (types.contains(spelling)) {
            if (record) record->dependencies[spelling] = types.at(spelling);
            return types.at(spelling);
        }
        if (inputs && inputs->expressions.contains(spelling) &&
            inputs->expressions.at(spelling).kind == VulArgumentExpression::Type &&
            !isBasicVulType(spelling) && std::none_of(request.global_bundles.begin(), request.global_bundles.end(),
                                                     [&](const auto &b) { return b.name == spelling; })) {
            input(*inputs, spelling);
            if (record) record->dependencies[spelling] = inputs->result.types.at(spelling);
            return inputs->result.types.at(spelling);
        }
        auto signature = canonicalType({spelling, 0}, request.global_bundles);
        layout.type(signature);
        if (record && !isBasicVulType(spelling)) record->dependencies[spelling] = signature.toString();
        return signature.toString();
    }

    void aliasType(const Declaration &entry, const string &target) {
        const auto &id = entry.args.at(0);
        types[id] = target;
        module.bundles.push_back({"alias", entry.id, {{"name", id}, {"type", target}}});
    }

    // Each specialization owns its expanded expressions. Other instances
    // keep the original dimensions, member types and enum initializers.
    vulir::Node expandBundle(vulir::Node bundle) {
        if (bundle.kind == "alias") {
            auto &target = bundle.attrs.at("type");
            target = expand(target);
            if (bundle.dims)
                for (auto &dim : *bundle.dims) dim = expand(dim);
        }
        for (auto &member : bundle.members) {
            member.type = expand(member.type);
            for (auto &dim : member.dims) dim = expand(dim);
        }
        for (auto &item : bundle.enum_items)
            if (item.value) item.value = expand(*item.value);
        return bundle;
    }

    // Expand only a selected declaration. Guarded lists are walked separately
    // so a reference in an inactive branch cannot request a child export.
    void expandDeclaration(Declaration &entry) {
        for (auto &arg : entry.args) arg = expand(arg);
        if (entry.dims) for (auto &dim : *entry.dims) dim = expand(dim);
        auto selectors = [&](auto &child) {
            if (child) for (auto &index : child->indices) index = expand(index);
        };
        selectors(entry.child);
        if (entry.from) selectors(entry.from->child);
        if (entry.to) selectors(entry.to->child);
        if (entry.left) selectors(entry.left->child);
        if (entry.right) selectors(entry.right->child);
        if (entry.child || entry.name == "REGISTER" || entry.name.starts_with("ASYNC"))
            for (auto &[key, value] : entry.attrs)
                if (key == "type" || key == "depth" || key == "ports" || key.ends_with("width")) value = expand(value);
        for (auto &line : entry.body) line = expand(line);
        for (auto &field : entry.fields) field.type = expand(field.type);
        if (entry.hash) {
            entry.hash->type = expand(entry.hash->type);
            entry.hash->expr = expand(entry.hash->expr);
        }
        for (auto &endpoint : entry.endpoints) expandDeclaration(endpoint);
        for (auto &state : entry.states) expandDeclaration(state);
    }

    // Move caller-local types used across the boundary into a stable,
    // nominally scoped declaration. Keep their original C++ names as aliases.
    void shareType(const Declaration &entry) {
        const auto &id = entry.args.at(0);
        auto bundle = expandBundle(*entry.bundle);
        if (bundle.kind == "alias") {
            auto &target = bundle.attrs.at("type");
            target = type(target);
            if (!bundle.dims || bundle.dims->empty()) {
                aliasType(entry, target);
                return;
            }
            for (auto &dim : *bundle.dims) dim = std::to_string(number(dim));
        }
        for (auto &member : bundle.members) {
            member.type = type(member.type);
            for (auto &dim : member.dims) dim = std::to_string(number(dim));
        }
        for (auto &item : bundle.enum_items)
            if (item.value) item.value = std::to_string(number(*item.value));
        auto concrete = staticalizeBundle(bundle, values);
        std::ostringstream identity;
        identity << (request.scope.empty() ? module.name : request.scope) << ':' << id << ':' << entry.name;
        for (const auto &m : concrete.members) {
            identity << '/' << m.name << ':' << m.type.toString();
            for (auto n : m.dims) identity << '[' << n << ']';
        }
        for (const auto &e : bundle.enum_items) identity << '/' << e.name << '=' << e.value.value_or("");
        for (const auto &[n, v] : bound.parameters) identity << '/' << n << '=' << v;
        for (const auto &[n, v] : bound.types) identity << '/' << n << '=' << v;
        for (const auto &[n, v] : bound.options) identity << '/' << n << '=' << v;
        concrete.name = "VulType_" + vulcomponent::digest(identity.str()).substr(0, 32);
        auto name = concrete.name;
        auto &globals = request.global_bundles;
        if (std::none_of(globals.begin(), globals.end(), [&](auto &b) { return b.name == name; })) {
            globals.push_back(std::move(concrete));
            if (bundle.kind == "alias") {
                name = canonicalType({name, 0}, globals).type;
                if (name != globals.back().name) globals.pop_back();
            }
        }
        layout.type({name, 0});
        aliasType(entry, name);
    }

    void resolve(const string &id) {
        if (resolved.contains(id)) return;
        const auto &entry = declarations.at(id);
        vulir::withSource(entry.source,{},[&] { resolveDeclaration(id,entry); });
    }

    void resolveDeclaration(const string &id, const Declaration &entry) {
        Visit visit(stack, id);
        const auto &kind = entry.name;
        const auto &args = request.args;
        const auto *frozen = scope == Scope::Body ? nullptr : request.frozen;
        VulErrorContextGuard guard{"binding " + kind + " " + id + " at " + location(context, entry)};
        const auto &expression = entry.args.size() > 1 ? entry.args.at(1) : string{};
        const char *origin = scope == Scope::Test ? "test" : kind == "DERIVED" ? "derived" :
                             kind == "EXPORT_VALUE" || kind == "EXPORT_TYPE" ? "export" :
                             kinds.contains(kind) ? "default" : nullptr;
        Recording trace(record,origin ? beginRecord(bound.trace,id,origin,expression,&entry) : nullptr);
        if (kind == "TYPE_PARAMETER" || kind == "EXPORT_TYPE") {
            string selected;
            if (kind == "TYPE_PARAMETER") {
                if (frozen && frozen->types.contains(id)) selected = frozen->types.at(id);
                else if (args.types.contains(id)) {
                    auto sig = canonicalType(parseTypeSignature(args.types.at(id), request.global_config),
                                             request.global_bundles);
                    layout.type(sig);
                    selected = sig.toString();
                } else if (expression.empty()) {
                    throw VulException("E_ARG: missing required TYPE(" + id + ")");
                } else selected = type(expression);
                bound.types[id] = selected;
            } else {
                selected = frozen && frozen->exported_types.contains(id) ? frozen->exported_types.at(id) : type(expression);
                bound.exported_types[id] = selected;
            }
            aliasType(entry, selected);
        } else if (kind == "OPTION_PARAMETER") {
            const string selected = args.options.contains(id) ? args.options.at(id) : expression;
            std::ostringstream choices;
            for (size_t i = 2; i < entry.args.size(); ++i) {
                auto &candidate = entry.args[i];
                if (candidate == selected) {
                    bound.options[id] = selected;
                    module.bound_constants[id] = values[id] = values.at(candidate);
                }
                choices << ' ' << candidate;
            }
            if (!bound.options.contains(id))
                throw VulException("E_ARG: OPTION(" + id + ")=" + selected + ", expected one of" + choices.str());
        } else if (entry.bundle) {
            shareType(entry);
        } else if (kinds.contains(kind)) {
            const bool is_bool = kind == "BOOL_PARAMETER";
            ConfigRealValue value;
            bool boolean = false;
            if (frozen && frozen->parameters.contains(id)) {
                value = frozen->parameters.at(id);
                boolean = frozen->booleans.contains(id);
            } else if (args.values.contains(id)) {
                value = args.values.at(id);
                boolean = args.booleans.contains(id);
            } else value = number(expression, &boolean);
            if ((is_bool && (!boolean || (value != 0 && value != 1))) ||
                (!is_bool && boolean && args.values.contains(id)))
                throw VulException("E_ARG: PARAM(" + id + ") expects " +
                    (is_bool ? "bool (true or false)" : "integer") + ", got " + std::to_string(value));
            if (is_bool || (scope == Scope::Test && boolean)) {
                booleans.insert(id);
                bound.booleans.insert(id);
            }
            bound.parameters[id] = values[id] = value;
        } else {
            bool boolean = false;
            ConfigRealValue value;
            if (kind == "DERIVED" && frozen && frozen->derived.contains(id)) {
                value = frozen->derived.at(id);
                boolean = frozen->booleans.contains(id);
            } else if (kind == "EXPORT_VALUE" && frozen && frozen->exported_values.contains(id)) {
                value = frozen->exported_values.at(id);
                boolean = frozen->booleans.contains(id);
            } else value = number(expression, &boolean);
            if (boolean) {
                booleans.insert(id);
                if (scope != Scope::Body && kind != "CONFIG") bound.booleans.insert(id);
            }
            module.bound_constants[id] = values[id] = value;
            if (kind == "DERIVED" && scope != Scope::Body) bound.derived[id] = value;
            if (kind == "EXPORT_VALUE") bound.exported_values[id] = value;
        }
        resolved.insert(id);
    }

    // Sites run from the instance to the last alias. Keep their bindings
    // separate so diagnostics and override history refer to the right site.
    VulTempInstance bindChild(VulTempInstance inst, const vector<const Declaration *> &sites,
                              const VulArgumentExpressions *overrides) {
        auto &arguments = inst.arguments;
        if (overrides) arguments = evaluateInputs(*overrides, &inst);
        std::set<string> fixed;
        for (const auto *site : sites) {
            for (const auto &[id, form, expression] : site->bindings) {
                if (!fixed.insert(id).second) throw VulException("E_ARG: alias argument already bound: " + id);
                const bool replaced = overrides && overrides->contains(id);
                VulBindingRecord *assignment = nullptr;
                if (request.trace) {
                    const bool alias = site->name == "MODULE_ALIAS";
                    const auto *origin = form == "coord" ? "coordinate" : alias ? "alias" : "instance";
                    const auto display = form == "coord" ? "COORD(" + expression + ")" : expression;
                    if (replaced) {
                        auto prior = std::make_shared<VulBindingRecord>();
                        assignment = prior.get();
                        fillRecord(*assignment, origin, display, site);
                        arguments.trace->at(id).replaces = std::move(prior);
                    } else assignment = beginRecord(arguments.trace, id, origin, display, site);
                    if (alias) assignment->alias = site->args[0];
                }
                if (replaced) continue;
                Recording trace(record, assignment);
                if (form == "type") {
                    arguments.types[id] = type(expression);
                } else if (form == "option") {
                    auto value = trim(expression);
                    if (declarations.contains(value)) resolve(value);
                    arguments.options[id] = bound.options.contains(value) ? bound.options.at(value) : value;
                    if (record && bound.options.contains(value)) record->dependencies[value] = bound.options.at(value);
                } else if (form == "coord") {
                    auto dimension = number(expression);
                    if (record) record->coordinate_axis = dimension;
                    inst.coordinate_bindings.emplace_back(dimension, id);
                } else {
                    bool boolean = false;
                    auto value = number(expression, &boolean);
                    if (boolean) arguments.booleans.insert(id);
                    arguments.values[id] = value;
                }
            }
        }
        return inst;
    }

    VulArguments elementArguments(const VulTempInstance &decl, const vector<ConfigRealValue> &coordinates) {
        if (decl.element_binding && decl.element_binding->coordinates == coordinates)
            return decl.element_binding->arguments;
        auto args = decl.arguments;
        std::set<ConfigRealValue> axes;
        for (const auto &[dim, id] : decl.coordinate_bindings) {
            if (dim < 0 || dim >= static_cast<ConfigRealValue>(coordinates.size()))
                throw VulException("E_BIND: COORD dimension out of range for " + decl.name);
            if (!axes.insert(dim).second)
                throw VulException("E_BIND: duplicate COORD binding for " + decl.name);
            args.values[id] = coordinates.at(dim);
        }
        return args;
    }

    VulTempInstance &instance(const string &name) {
        if (instances.contains(name)) return instances.at(name);
        if (!children.contains(name)) throw VulException("E_BIND: unknown child " + name);
        const auto &entry = children.at(name);
        return vulir::withSource(entry.source,{},[&]() -> VulTempInstance & { return bindInstance(name,entry); });
    }

    VulTempInstance &bindInstance(const string &name, const Declaration &entry) {
        Visit visit(stack, name);
        Recording pause(record,nullptr);
        VulErrorContextGuard guard{"binding child " + name + " at " + location(context, entry)};
        vector<const Declaration *> sites{&entry};
        auto shape = entry;
        auto &target = shape.attrs.at("module");
        std::set<string> seen;
        while (aliases.contains(target)) {
            if (!seen.insert(target).second) throw VulException("E_CYCLE: recursive MODULE_ALIAS " + target);
            const auto &alias = aliases.at(target);
            sites.push_back(&alias);
            target = alias.args[1];
        }
        auto *overrides = request.overrides ? request.overrides(target, name) : nullptr;
        auto *indices = overrides ? request.override_indices : nullptr;
        bool element = indices && !indices->empty();
        // Dimensions and clocks belong to the instance, even when a single
        // element gets different arguments from a test override.
        if (shape.dims) for (auto &dim : *shape.dims) dim = expand(dim);
        for (auto &[key,value] : shape.attrs)
            if (key == "clock_div" || key == "clock_phase") value = expand(value);
        VCPPModuleContext scratch;
        VCPPModuleHandlerRegistry::instance().run(scratch, shape);
        const auto &prototype = scratch.temp.instances.at(0);
        auto base = bindChild(prototype, sites, element ? nullptr : overrides);
        auto &decl = instances.emplace(name,std::move(base)).first->second;
        if (indices && indices->size() != decl.array_dims.size())
            throw VulException("E_BIND: --instance must specify all coordinates of " + name);
        if (element) {
            // An export used by this override can refer to an untouched
            // sibling in the same array, but may not depend on itself.
            pending_selection = name;
            for (size_t i = 0; i < indices->size(); ++i) {
                if (indices->at(i) >= number(decl.array_dims[i]))
                    throw VulException("E_BIND: --instance coordinate out of range for " + name);
            }
            auto variant = bindChild(prototype, sites, overrides);
            decl.element_binding = std::make_shared<VulElementBinding>(
                VulElementBinding{*indices,elementArguments(variant,*indices)});
            pending_selection.clear();
        }
        return decl;
    }

    const VulBindings &child(const string &path) {
        const auto open = path.find('[');
        const auto name = trim(path.substr(0, open));
        const auto &decl = instance(name);
        vector<ConfigRealValue> coordinates;
        string actual = name;
        size_t pos = open;
        while (pos != string::npos) {
            const auto end = path.find(']', pos + 1);
            if (path[pos] != '[' || end == string::npos || coordinates.size() >= decl.array_dims.size())
                throw VulException("E_BIND: invalid coordinates in child export: " + path);
            const auto expr = trim(path.substr(pos + 1, end - pos - 1));
            if (expr == "*") throw VulException("E_BIND: child exports need concrete coordinates: " + path);
            auto index = number(expr);
            if (index < 0 || index >= number(decl.array_dims.at(coordinates.size())))
                throw VulException("E_BIND: child export coordinate out of range: " + path);
            coordinates.push_back(index);
            actual += "[" + std::to_string(index) + "]";
            pos = path.find_first_not_of(" \t\n\r", end + 1);
        }
        if (coordinates.size() != decl.array_dims.size())
            throw VulException("E_BIND: child export requires all coordinates: " + path);
        if (child_specs.contains(actual)) return child_specs.at(actual);
        if (request.override_indices && pending_selection == name && *request.override_indices == coordinates)
            throw VulException("E_CYCLE: --instance override depends on its own export at " + actual);
        auto args = elementArguments(decl,coordinates);
        if (!request.exports) throw VulException("E_BIND: child exports unavailable for " + actual);
        auto result = request.exports(decl.module_name, actual, args);
        return child_specs.emplace(actual, std::move(result)).first->second;
    }

    void typeSyntax(const string &spelling) {
        auto t = trim(spelling);
        if (t.starts_with("Int<") && t.ends_with(">")) {
            number(t.substr(4, t.size()-5), nullptr, true);
            return;
        }
        t = trim(expand(t, true));
        if (!isBasicVulType(t) && !isValidIdentifier(t)) throw VulException("E_ARG: malformed type " + t);
    }

    // Walk guards before expanding references in their bodies. An inactive
    // group is syntax-checked without resolving parameters or child exports.
    void stagedDeclarations(const Declaration &entry, vector<Declaration> *selected) {
        for (auto item : entry.nested) {
            VulErrorContextGuard guard{item.name + " at " + location(context, item)};
            if (item.name == "WHEN") {
                if (!item.has_body) throw VulException("E_ARG: WHEN expects a block");
                const auto enabled = number(item.args.at(0), nullptr, !selected);
                stagedDeclarations(item, enabled ? selected : nullptr);
                continue;
            }
            if (!((item.name == "STAGE" && item.has_body) ||
                  (item.name == "PIPEVAR" && !item.has_body)))
                throw VulException("E_SP_POS: expected STAGE block or PIPEVAR declaration");
            if (!selected) {
                if (item.name == "PIPEVAR") typeSyntax(item.args.at(1));
                continue;
            }
            expandDeclaration(item);
            selected->push_back(std::move(item));
        }
    }

    void checkInactive(const Declaration &entry, bool compile_time) {
        const auto &kind = entry.name;
        const auto &args = entry.args;
        auto syntax = [&](const string &expr) { number(expr, nullptr, true); };
        if (kind == "REQUIRE") syntax(args[0]);
        if (isConstant(kind) || kind == "PARAMETER" || kind == "BOOL_PARAMETER") syntax(args[1]);
        if ((kind == "EXPORT_TYPE" || kind == "TYPE_PARAMETER" || kind == "REGISTER" ||
             kind == "WIRE" || kind == "QUEUE" || kind == "ASYNCQUEUE" ||
             kind == "BRAM" || kind == "LINKEDLIST") && args.size() > 1)
            typeSyntax(args[1]);
        if (kind == "USE_CHILD_QUERY") typeSyntax(entry.attrs.at("type"));
        if (entry.dims) for (const auto &dim : *entry.dims) syntax(dim);
        if (kind == "CHILD_INSTANCE")
            for (const auto &[key,value] : entry.attrs)
                if (key == "clock_div" || key == "clock_phase") syntax(value);
        for (const auto &binding : entry.bindings) {
            if (binding.form == "param" || binding.form == "coord") syntax(binding.value);
            else if (binding.form == "type") typeSyntax(binding.value);
        }
        for (const auto &arg : args) {
            auto attr = parseKeyValueArg(arg);
            if (!attr) continue;
            const auto &[key, value] = *attr;
            if (key == "type") typeSyntax(value);
            else if (key == "clock_div" || key == "clock_phase" || key == "width" ||
                     key == "enq_width" || key == "deq_width" || key == "ports") syntax(value);
        }
        // The public declaration for an inherited implementation may itself
        // be inactive. The IR already describes its syntax.
        if (compile_time || kind == "CHILD_INSTANCE" || kind == "SERVICE_IMPL" || kind == "QUERY_IMPL") return;
        if (kind == "STAGED_PIPELINE") stagedDeclarations(entry, nullptr);
        VCPPModuleContext scratch;
        if (entry.bundle) {
            const auto &bundle = *entry.bundle;
            scratch.declareName(bundle.attrs.at("name"), kind, entry);
            if (bundle.kind == "alias") typeSyntax(bundle.attrs.at("type"));
            if (bundle.dims)
                for (const auto &dim : *bundle.dims) syntax(dim);
            for (const auto &field : bundle.members) {
                typeSyntax(field.type);
                for (const auto &dim : field.dims) syntax(dim);
            }
            for (const auto &item : bundle.enum_items) if (item.value) syntax(*item.value);
            return;
        }
        VCPPModuleHandlerRegistry::instance().run(scratch, entry);
        for (const auto &field : entry.fields) typeSyntax(field.type);
        for (const auto &q : scratch.temp.queries) typeSyntax(q.ret_type);
    }

    // Classify value-only guards by the depth of their dependencies so a
    // domain check (BANKS > 0) precedes a check of a dependent quotient,
    // even when BANKS is a DERIVED and the declarations are out of order.
    // Defer references to types, children and guarded declarations until
    // their names are available. No default expression is evaluated here.
    void earlyConstraints() {
        using Depth = std::optional<size_t>;
        map<string, Depth> depths;
        auto depth = [&](auto &self, const string &expr) -> Depth {
            string error;
            uint32_t position = 0;
            auto tokens = config_parser::tokenizeConfigValueExpression(expr, position, error);
            if (!tokens) return {};
            size_t result = 0;
            for (const auto &token : *tokens) {
                const auto &id = token.text;
                if (token.type != config_parser::TokenType::Identifier || values.contains(id)) continue;
                auto ref = declarations.find(id);
                if (ref == declarations.end()) return {};
                const auto &entry = ref->second;
                if (entry.name == "TYPE_PARAMETER" || (!kinds.contains(entry.name) && !isConstant(entry.name)))
                    return {};
                auto [it, first] = depths.try_emplace(id);
                if (first) {
                    if (request.args.values.contains(id) || entry.name == "OPTION_PARAMETER") it->second = 0;
                    else it->second = self(self, entry.args.at(1));
                }
                if (!it->second) return {};
                result = std::max(result, *it->second + 1);
            }
            return result;
        };
        std::multimap<size_t, Declaration> ready;
        std::erase_if(constraints, [&](const Declaration &constraint) {
            auto level = depth(depth, constraint.args[0]);
            if (!level) return false;
            ready.emplace(*level, constraint);
            return true;
        });
        for (const auto &[_, constraint] : ready) checkConstraint(constraint);
    }

    // Collect declarations before resolving any references. A discarded
    // branch is parsed using private scratch state; names never leak out.
    void collect(const vector<Declaration> &entries, vector<Declaration> &active, bool enabled) {
        for (const auto &entry : entries) try {
            const auto &kind = entry.name;
            if (kind == "WHEN") continue;
            const bool parameter = kinds.contains(kind);
            const bool exported = kind == "EXPORT_VALUE" || kind == "EXPORT_TYPE";
            const bool compile_time = parameter || isConstant(kind) || exported || kind == "REQUIRE" ||
                                      kind == "MODULE_ALIAS";
            if (compile_time && entry.has_body)
                throw VulException("E_ARG: " + kind + " cannot have a body at " + location(context, entry));
            if (scope == Scope::Body && (parameter || exported))
                throw VulException("E_INTERFACE: default implementation cannot contain '" + kind +
                    "'; declare module interface ports and parameters in INTERFACE at " + location(context, entry));
            if (scope == Scope::Interface && (kind == "CONFIG" || kind == "MODULE_ALIAS" || entry.bundle ||
                                              kind == "CHILD_INSTANCE"))
                throw VulException("E_INTERFACE: INTERFACE may only contain PARAMETER and public declarations; got '" +
                                   kind + "' at " + location(context, entry));
            if (!enabled) {
                VulErrorContextGuard guard{"checking disabled " + kind + " at " + location(context, entry)};
                checkInactive(entry, compile_time);
                continue;
            }
            if (kind == "REQUIRE") {
                constraints.push_back(entry);
            } else if (kind == "MODULE_ALIAS") {
                context.declareName(entry.args[0], kind, entry);
                aliases.emplace(entry.args[0], entry);
            } else if (kind == "CHILD_INSTANCE") {
                const auto &name = entry.attrs.at("name");
                context.declareName(name, kind, entry);
                children.emplace(name, entry);
                child_order.push_back(name);
            } else if (compile_time || entry.bundle) {
                const auto &id = entry.args[0];
                context.declareName(id, kind, entry);
                declarations.emplace(id, entry);
                if (entry.bundle) bundles.push_back(entry);
                if (kind == "OPTION_PARAMETER") {
                    for (size_t i = 2; i < entry.args.size(); ++i) {
                        const auto &item = entry.args[i];
                        // Literals are identified by name, even when two
                        // option lists overlap or have different orders.
                        if (!option_literals.insert(item).second) continue;
                        if (values.contains(item) || context.local_names.contains(item))
                            throw VulException("E_ARG: ambiguous option literal " + item);
                        context.declareName(item, "OPTION", entry);
                        module.bound_constants[item] = values[item] = option_literals.size() - 1;
                    }
                }
            } else active.push_back(entry);
        } catch (...) {
            vulir::rethrowWithSource(entry.source);
        }
        if (enabled && !constraints.empty() && (!request.frozen || scope == Scope::Body)) earlyConstraints();
        for (const auto &entry : entries) try {
            if (entry.name != "WHEN") continue;
            if (!entry.has_body) throw VulException("E_ARG: WHEN expects a block at " + location(context, entry));
            VulErrorContextGuard guard{"evaluating WHEN at " + location(context, entry)};
            if (!enabled) number(entry.args[0], nullptr, true);
            collect(entry.nested, active, enabled && number(entry.args[0]));
        } catch (...) {
            vulir::rethrowWithSource(entry.source);
        }
    }

    void validateArgs() {
        auto check = [&](const string &name, const string &expected) {
            auto item = declarations.find(name);
            if (item == declarations.end() || !kinds.contains(item->second.name)) {
                string allowed;
                for (const auto &[id, entry] : declarations)
                    if (kinds.contains(entry.name)) allowed += " " + id;
                throw VulException("E_ARG: Unknown child PARAMETER: " + name + ", candidates:" + allowed);
            }
            const auto &kind = kinds.at(item->second.name);
            if (kind != expected && !(expected == "int" && kind == "bool"))
                throw VulException("E_ARG: " + name + " expects " + kind + ", got " + expected);
        };
        for (const auto &[name, _] : request.args.values) check(name, "int");
        for (const auto &[name, _] : request.args.types) check(name, "type");
        for (const auto &[name, _] : request.args.options) check(name, "option");
    }

    void checkConstraint(const Declaration &constraint) try {
        const auto &args = constraint.args;
        VulErrorContextGuard guard{"checking REQUIRE(" + args[0] + ") at " + location(context, constraint)};
        if (number(args[0])) return;
        string detail;
        for (const auto &[key, value] : bound.parameters)
            detail += " " + key + "=" + std::to_string(value);
        for (const auto &[key, value] : bound.options) detail += " " + key + "=" + value;
        for (const auto &[key, value] : bound.types) detail += " " + key + "=" + value;
        throw VulException("E_CONSTRAINT: " + args[1] + " (" + args[0] + ")" + detail);
    } catch (...) {
        vulir::rethrowWithSource(constraint.source);
    }

public:
    VulArguments evaluateInputs(const VulArgumentExpressions &expressions, VulTempInstance *child = nullptr) {
        Inputs inputs{expressions, {}, {}, {}};
        // Keep test-only names out of the parent symbol table. A literal
        // shared with an option in the parent has the same identity there.
        ConfigRealValue next_literal = option_literals.size();
        for (const auto &[id, arg] : expressions) {
            if (child && arg.kind == VulArgumentExpression::Value) {
                if (auto axis = parseCoordinateBindingValue(arg.expression)) {
                    Recording trace(record,beginRecord(inputs.result.trace,id,"cli",arg.expression));
                    auto dimension = number(*axis);
                    if (record) record->coordinate_axis = dimension;
                    inputs.coordinate_axes[id] = dimension;
                    child->coordinate_bindings.emplace_back(dimension, id);
                }
            }
            if (arg.kind != VulArgumentExpression::Option || arg.choices.empty()) continue;
            input(inputs,id);
            for (const auto &literal : arg.choices) {
                if (!inputs.symbols.contains(literal))
                    inputs.symbols[literal] = values.contains(literal) ? values.at(literal) : next_literal++;
            }
            inputs.symbols[id] = inputs.symbols.at(inputs.result.options.at(id));
        }
        for (const auto &[id, arg] : expressions)
            if (!inputs.coordinate_axes.contains(id)) input(inputs, id);
        return std::move(inputs.result);
    }

    Resolver(VCPPModuleContext &context, Scope scope)
        : context(context), request(*context.binding), module(context.temp), bound(module.bindings),
          scope(scope), layout(request.global_bundles), values(request.global_config), booleans(bound.booleans), types(bound.types) {
        if (request.global_booleans)
            booleans.insert(request.global_booleans->begin(), request.global_booleans->end());
        // The implementation is a second pass over the same module. Its
        // child overrides must allocate new literals after the public ones.
        if (scope == Scope::Body)
            for (const auto &[name, kind] : context.local_names)
                if (kind == "OPTION") option_literals.insert(name);
        values.insert(bound.parameters.begin(), bound.parameters.end());
        values.insert(module.bound_constants.begin(), module.bound_constants.end());
        types.insert(bound.exported_types.begin(), bound.exported_types.end());
    }

    void run(vector<Declaration> &entries) {
        vector<Declaration> active;
        collect(entries, active, true);
        auto before = [](const Declaration &a, const Declaration &b) {
            return a.order < b.order;
        };
        // Preserve ordering even when guarded declarations interleave with
        // unconditional ones (notably forward declarations and TICK_IMPL).
        std::stable_sort(active.begin(), active.end(), before);
        std::stable_sort(bundles.begin(), bundles.end(), before);
        std::stable_sort(child_order.begin(), child_order.end(), [&](const auto &a, const auto &b) {
            return before(children.at(a), children.at(b));
        });
        if (scope != Scope::Body) validateArgs();
        if (!request.frozen || scope == Scope::Body)
            for (const auto &entry : constraints) checkConstraint(entry);
        for (const auto &[id, decl] : declarations)
            if (kinds.contains(decl.name)) resolve(id);
        for (const auto &[id, decl] : declarations)
            if (!decl.bundle) resolve(id);
        for (const auto &[id, _] : children) instance(id);

        // Keep strictly local bundle declarations in their original scope
        // and order. Only a reference across a template boundary hoists one.
        for (auto &entry : active) try {
            expandDeclaration(entry);
            if (entry.name == "STAGED_PIPELINE") stagedDeclarations(entry, &entry.selected_body);
            // Independently declared structures with the same local name
            // must not become interchangeable at a transaction boundary.
            auto promote = [&](const string &name) {
                auto decl = declarations.find(trim(name));
                if (decl != declarations.end() && decl->second.bundle) resolve(decl->first);
            };
            if (entry.name == "QUERY") promote(entry.args[1]);
            if (entry.name == "USE_CHILD_QUERY") promote(entry.attrs.at("type"));
            for (const auto &field : entry.fields) promote(field.type);
        } catch (...) {
            vulir::rethrowWithSource(entry.source);
        }
        for (const auto &entry : bundles)
            if (!resolved.contains(entry.args[0]))
                module.bundles.push_back(expandBundle(*entry.bundle));
        for (const auto &id : child_order) module.instances.push_back(std::move(instances.at(id)));
        entries = std::move(active);
    }
};
} // namespace

pair<ConfigRealValue, bool> evaluateHeaderConstant(const string &expression,
        const VulStaticConfigLib &values, const std::set<string> &booleans) {
    auto lookup = [&](const string &id) {
        auto found = values.find(id);
        if (found == values.end())
            throw VulException("E_CONSTRAINT: Undefined config identifier: " + id + ": " + expression);
        return found->second;
    };
    bool boolean = false;
    auto value = evaluateNumber(expression, expression, lookup, booleans, {}, &boolean, false);
    return {value, boolean};
}

void specialize(vector<Declaration> &entries, VCPPModuleContext &context, Scope scope) {
    Resolver(context, scope).run(entries);
}

VulArguments evaluateArguments(VulStaticProject &project, const VulArgumentExpressions &bindings) {
    if (bindings.empty()) return {};
    VulArguments empty;
    VulBindingContext binding{project.global_configlib, project.global_bundlelib, empty, {},
                              nullptr, false, {}, &project.global_booleans};
    binding.trace = true;
    VCPPModuleContext context;
    context.binding = &binding;
    return Resolver(context, Scope::Module).evaluateInputs(bindings);
}

vector<VulParameterSchema> parameterSchema(const vector<Declaration> &entries) {
    vector<VulParameterSchema> result;
    std::set<string> seen;
    for (const auto &entry : entries) {
        if (!kinds.contains(entry.name)) continue;
        const auto &name = entry.args.at(0);
        if (!seen.insert(name).second) throw VulException("E_ARG: duplicate parameter " + name);
        VulParameterSchema schema{name, kinds.at(entry.name)};
        if (entry.args.size() > 1) schema.default_value = entry.args[1];
        if (entry.name == "OPTION_PARAMETER")
            schema.options.assign(entry.args.begin() + 2, entry.args.end());
        result.push_back(std::move(schema));
    }
    return result;
}

} // namespace vulgeneric
