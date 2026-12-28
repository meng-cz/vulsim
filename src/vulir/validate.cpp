#include "vulir/location_error.hpp"
#include "validate.hpp"
#include "code_codec.hpp"
#include "document_schema.hpp"
#include "arguments.hpp"
#include "kinds.hpp"
#include "navigation.hpp"
#include "errormsg.hpp"

#include <algorithm>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace vulir {

Diagnostic failure(ErrorCode code, string message, string path, string unit_id, string node_id) noexcept {
    Diagnostic d{code, std::move(message), std::move(path), std::move(unit_id), std::move(node_id)};
    if (code == ErrorCode::IR_SEMANTIC || code == ErrorCode::IR_UNREACHABLE) d.phase = Phase::Semantics;
    if (code == ErrorCode::IR_GENERATION || code == ErrorCode::IR_IO) d.phase = Phase::Generation;
    return d;
}

namespace {
using enum ErrorCode;
using std::map;
using std::set;
using std::to_string;
using Origins = map<string, vector<Origin>>;

using namespace scope;

// Keep the exception text and source context used by the command line while
// exposing structured data to library clients.
struct ValidationError final : VulException {
    Diagnostic detail;

    explicit ValidationError(Diagnostic d)
        : VulException(string(d.name()) + (d.path.empty() ? "" : " at " + d.path) + ": " + d.message),
          detail(std::move(d)) {}
};

[[noreturn]] void fail(ErrorCode code, const string &path, const string &message, const string &first = {}) {
    auto d = failure(code, message, path);
    d.phase = Phase::Structure;
    if (!first.empty()) {
        d.message += ", first at " + first;
        d.related.push_back(first);
    }
    throw ValidationError(std::move(d));
}

string pointerToken(const string &key) {
    string result;
    for (char c : key) {
        if (c == '~') result += "~0";
        else if (c == '/') result += "~1";
        else result += c;
    }
    return result;
}

void check(bool ok, const string &path, const string &message) {
    if (!ok) fail(IR_SCHEMA, path, message);
}

bool alpha(char c) { return ('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z'); }
bool alnum(char c) { return alpha(c) || ('0' <= c && c <= '9'); }

bool id(const string &s) {
    return !s.empty() && s.size() <= 128 && alnum(s.front()) &&
        std::all_of(s.begin(), s.end(), [](char c) { return alnum(c) || c == '_' || c == '.' || c == ':' || c == '-'; });
}

bool name(const string &s) {
    return !s.empty() && (alpha(s.front()) || s.front() == '_') &&
        std::all_of(s.begin(), s.end(), [](char c) { return alnum(c) || c == '_'; });
}

bool text(const string &s) {
    return s.find('\0') == string::npos && s.find_first_not_of(" \t\r\n\f\v") != string::npos;
}

void checkStrings(const vector<string> &values, const string &path) {
    for (size_t i = 0; i < values.size(); ++i)
        check(text(values[i]), path + "/" + to_string(i), "expected nonblank text without NUL");
}

void checkDimensions(const vector<string> &dims, const string &path, bool syntax) {
    checkStrings(dims, path);
    if (!syntax) return;
    for (size_t i = 0; i < dims.size(); ++i)
        if (!hasSingleAxisSyntax(dims[i]))
            fail(IR_SCHEMA, path + "/" + to_string(i), "expected one dimension expression");
}

void checkBindings(const vector<Binding> &bindings, const string &path, bool actual, bool syntax) {
    map<string, size_t> seen;
    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto &[key, form, value] = bindings[i];
        const auto item = path + "/" + to_string(i);
        check(name(key), item + "/name", "invalid parameter name");
        check(form == "type" || form == "option" ||
              (actual ? form == "int" || form == "bool" : form == "param" || form == "coord"),
              item + "/form", "invalid binding form");
        check(text(value), item + "/value", "invalid parameter value");
        if (!syntax) continue;
        auto [previous, unique] = seen.emplace(key, i);
        if (!unique)
            fail(IR_BIND, item + "/name", "E_ARG: duplicate argument " + key,
                 path + "/" + to_string(previous->second) + "/name");
    }
}

void checkAttrs(const Node &node, const Kind &shape, const string &path, bool syntax) {
    const auto &kind = node.kind;
    for (const auto &key : shape.required)
        check(node.attrs.contains(key), path + "/" + key, kind + " requires '" + key + "'");
    for (const auto &[key, value] : node.attrs) {
        const string field = path + "/" + pointerToken(key);
        check(std::ranges::find(shape.required, key) != shape.required.end() ||
              std::ranges::find(shape.optional, key) != shape.optional.end(),
              field, kind + " has unknown attribute '" + key + "'");
        // The value of a named attribute must not include its assignment
        // delimiter. A second '=' turns the internal key=value into equality.
        if (syntax && std::ranges::find(shape.prefix, key) == shape.prefix.end()) {
            const auto first = value.find_first_not_of(" \t\r\n\f\v");
            if (first != string::npos && value[first] == '=')
                fail(IR_SCHEMA, field, "unexpected '=' before attribute value");
        }
        if (key == "name" || key == "module" || key == "enq" || key == "deq" || key == "port" ||
            key == "alias" || (kind == "option_parameter" && key == "default"))
            check(name(value), field, "invalid name '" + value + "'");
        else if (key == "clock_domain")
            check(name(value) && alpha(value.front()) && value.find("__") == string::npos, field, "invalid clock_domain");
        else if (key == "message")
            check(value.find('\0') == string::npos, field, "NUL in message");
        else if (key == "init")
            check(id(value), field, "invalid asset slot");
        else if (key == "ready")
            check(text(value) && validCodeText(value), field, "expected nonblank UTF-8 code without NUL");
        else if (const auto *f = describeKind(kind).canonicalField("attrs."+key); f && !f->values.empty()) {
            if (std::ranges::find(f->values,value) == f->values.end()) {
                if (kind=="connect") fail(IR_CONNECT,field,"unknown connection mode");
                string message = kind=="bram" ? "BRAM mode must be 'generic' or '1rw'" :
                    key+" must be "+f->values.front()+(f->values.size()==3 ? ", "+f->values[1] : "")+" or "+f->values.back();
                fail(IR_SCHEMA,field,message);
            }
        }
        else check(text(value), field, "expected nonblank text without NUL");
    }
}

void checkChild(const Child &child, const string &path, bool syntax) {
    check(name(child.name), path + "/name", "invalid child name");
    checkStrings(child.indices, path + "/indices");
    if (!syntax) return;
    for (size_t i = 0; i < child.indices.size(); ++i)
        if (!hasSingleAxisSyntax(child.indices[i]))
            fail(IR_CONNECT, path + "/indices/" + to_string(i), "expected one selector expression");
}

void checkConnections(const Node &n, const string &path, bool syntax) {
    const auto &k = n.kind;
    if (n.child || syntax)
        check(n.child.has_value() == (k == "use_child_query" || k == "use_child_service"),
              path + "/child", "missing or unexpected child");
    if (n.child) checkChild(*n.child, path + "/child", syntax);
    if (k == "connect") {
        const auto &mode = n.attrs.at("mode");
        auto endpoint = [&](const optional<Endpoint> &ep, bool child, const string &key) {
            if (!ep) {
                if (syntax) fail(IR_CONNECT, path + key, "missing endpoint for " + mode);
                return;
            }
            if (!name(ep->port)) fail(IR_CONNECT, path + key + "/port", "invalid port name");
            if (syntax && ep->child.has_value() != child)
                fail(IR_CONNECT, path + key + "/child", "invalid endpoint for " + mode);
            if (ep->child) checkChild(*ep->child, path + key + "/child", syntax);
        };
        endpoint(n.from, mode != "s_cs", "/from");
        endpoint(n.to, mode == "s_cs" || mode == "cr_cs", "/to");
    } else check(!n.from && !n.to, path + (n.from ? "/from" : "/to"), "unexpected transaction endpoint");
    if (k == "connect_async") {
        auto ref = [&](const optional<AsyncRef> &r, const string &key) {
            if (!r) {
                if (syntax) fail(IR_CONNECT, path + key, "missing async endpoint");
                return;
            }
            if (r->child) checkChild(*r->child, path + key + "/child", syntax);
            if (!r->port.empty() && !name(r->port)) fail(IR_CONNECT, path + key + "/port", "invalid port name");
            if (!r->queue.empty() && !name(r->queue)) fail(IR_CONNECT, path + key + "/queue", "invalid queue name");
            if (!r->side.empty() && r->side != "enq" && r->side != "deq")
                fail(IR_CONNECT, path + key + "/side", "expected enq or deq");
            const bool port = !r->port.empty() && r->queue.empty() && r->side.empty();
            const bool queue = !r->queue.empty() && !r->side.empty() && r->port.empty() && !r->child;
            if (syntax && !port && !queue)
                fail(IR_CONNECT, path + key, "expected child.port, queue.enq/queue.deq or parent port");
        };
        ref(n.left, "/left");
        ref(n.right, "/right");
    } else check(!n.left && !n.right, path + (n.left ? "/left" : "/right"), "unexpected async endpoint");
}

void checkRecords(const Node &n, const string &path, bool syntax, bool draft) {
    const auto &k = n.kind;
    const auto &spec = describeKind(k);
    if (n.dims) {
        check(spec.canonicalField("dims"), path + "/dims", "unexpected dimensions");
        checkDimensions(*n.dims, path + "/dims", syntax);
    }
    if (n.hash) {
        check(spec.canonicalField("hash"), path + "/hash", "unexpected hash");
        auto part = [&](const string &value, const string &key) {
            check(text(value) && (!syntax || value.find_first_of("\n\r;") == string::npos),
                  path + "/hash/" + key, "Expected single-line KeyHash(integer_type, expression)");
        };
        part(n.hash->type, "type");
        part(n.hash->expr, "expr");
        check(validCodeText(n.hash->expr), path + "/hash/expr", "expected UTF-8 code without NUL");
    }
    if (!n.bindings.empty()) {
        check(spec.canonicalField("bindings"), path + "/bindings", "unexpected bindings");
        checkBindings(n.bindings, path + "/bindings", false, syntax);
    }
    check(spec.canonicalField("handshake") || !n.handshake, path + "/handshake", "unexpected handshake");
    check(spec.canonicalField("debug") || !n.debug, path + "/debug", "unexpected debug");
    check(spec.canonicalField("fields") || n.fields.empty(), path + "/fields", "unexpected fields");
    check(spec.canonicalField("members") || n.members.empty(), path + "/members", "unexpected members");
    const auto enumPath = path + (draft ? "/enum_items" : "/items");
    if (syntax || !n.enum_items.empty())
        check((k == "enum") == !n.enum_items.empty(), enumPath, "missing or unexpected enum items");
    if (syntax || !n.items.empty())
        check((k == "option_parameter") == !n.items.empty(), path + "/items", "missing or unexpected option items");
    set<string> names;
    auto validName = [&](const string &key) { return name(key) && (!syntax || names.insert(key).second); };
    for (size_t i = 0; i < n.fields.size(); ++i) {
        const auto &[role, key, type] = n.fields[i];
        const auto field = path + "/fields/" + to_string(i);
        check(role == "arg" || role == "resp", field + "/role", "expected arg or resp");
        check(validName(key), field + "/name", "invalid or repeated transaction field " + key);
        check(text(type), field + "/type", "expected a transaction field type");
    }
    for (size_t i = 0; i < n.members.size(); ++i) {
        const auto &[key, type, dims] = n.members[i];
        const auto field = path + "/members/" + to_string(i);
        check(validName(key), field + "/name", "invalid or repeated member " + key);
        check(text(type), field + "/type", "expected a member type");
        checkDimensions(dims, field + "/dims", syntax);
    }
    for (size_t i = 0; i < n.enum_items.size(); ++i) {
        const auto &[key, value] = n.enum_items[i];
        const auto field = enumPath + "/" + to_string(i);
        check(validName(key), field + "/name", "invalid or repeated enum item " + key);
        if (value) check(text(*value), field + "/value", "invalid enum value");
    }
    for (size_t i = 0; i < n.items.size(); ++i)
        check(validName(n.items[i]),
              path + "/items/" + to_string(i), "E_ARG: invalid or repeated option");
    if (syntax && k == "option_parameter")
        check(names.contains(n.attrs.at("default")), path + "/default", "E_ARG: invalid default option");
}

void checkBehavior(const Node &n, Scope scope, const string &path, bool syntax) {
    const auto &k = n.kind;
    const bool inlineBody = k == "service" || k == "query";
    if (syntax && inlineBody) {
        if ((scope == Public || (scope == Harness && k == "query")) && n.body)
            fail(IR_SCOPE, path + "/body", "E_INTERFACE: " + k + " must be a declaration without code block");
        if ((scope == Implementation || (scope == Harness && k == "service")) && !n.body)
            fail(IR_SCOPE, path + "/body", "E_INTERFACE: " + k + " must provide an implementation block");
        if (n.attrs.contains("ready")) {
            if (!n.body) fail(IR_HANDSHAKE, path + "/ready", "SERVICE declaration cannot specify ready=<condition>");
            if (n.handshake == false)
                fail(IR_HANDSHAKE, path + "/ready", "SERVICE ready=<condition> conflicts with handshake=0");
        } else if (n.body && n.handshake == true)
            fail(IR_HANDSHAKE, path + "/ready", "SERVICE with handshake=1 requires ready=<condition>");
    } else if (!inlineBody && (syntax || n.body)) {
        bool required = describeKind(k).canonicalField("body") != nullptr;
        check(n.body.has_value() == required, path + "/body", k + (required ? " requires a body" : " cannot have a body"));
    }
    check(!n.reset || describeKind(k).canonicalField("reset"), path + "/reset", "unexpected reset");
    check(!n.init || describeKind(k).canonicalField("init"), path + "/init", "unexpected initializer");
    auto code = [&](const optional<Code> &c, const string &field) {
        if (!c) return;
        check(c->lang == Code{}.lang, path + field + "/lang", "expected normalized behavior language");
        check(validCodeText(c->text), path + field + "/text", "expected UTF-8 code without NUL");
    };
    code(n.body, "/body");
    code(n.reset, "/reset");
    code(n.init, "/init");
}

enum class Level { Format, Draft, UnitSyntax, DocumentSyntax };

struct LimitReached {};
struct Collector {
    const Document &doc;
    size_t limit;
    Level level;
    DiagnosticList list;
    void add(const std::exception &error) {
        if (list.diagnostics.size()==limit) {
            list.truncated = true;
            throw LimitReached{};
        }
        auto diag = diagnose(doc,error);
        if (level==Level::Format) diag.phase = Phase::Format;
        list.diagnostics.push_back(std::move(diag));
    }
};

struct Validator {
    Collector *collector = nullptr;
    template<class F> bool attempt(F action) {
        if (!collector) { action(); return true; }
        try { action(); return true; }
        catch (const ValidationError &error) { collector->add(error); return false; }
    }
    const Origins *origins;
    bool syntax, complete, draft;
    map<string, string> ids;
    set<string> assets, modules, harnesses;

    Validator(const Origins *origins, Level level)
        : origins(origins), syntax(level == Level::UnitSyntax || level == Level::DocumentSyntax),
          complete(level == Level::DocumentSyntax), draft(level == Level::Draft) {}

    string identify(const string &key, const string &path) {
        if (!id(key)) fail(IR_ID, path + "/id", "invalid id '" + key + "'");
        auto [previous, inserted] = ids.emplace(key, path + "/id");
        if (!inserted) fail(IR_ID, path + "/id", "duplicate id '" + key + "'", previous->second);
        string description = "VULIR " + key;
        if (origins && origins->contains(key)) {
            for (const auto &o : origins->at(key)) {
                if (o.kind != "text") continue;
                description += " at " + o.uri + ":" + to_string(1LL + o.start.line) + ":" + to_string(1LL + o.start.column);
                break;
            }
        }
        return description;
    }

    bool visit(const vector<Node> &nodes, Scope scope, const string &path) {
        bool valid = true;
        for (size_t i = 0; i < nodes.size(); ++i)
            valid &= attempt([&] { node(nodes[i], scope, path + "/" + to_string(i)); });
        return valid;
    }

    void pipeline(const Node &n, const string &path) {
        const bool staged = n.kind == "staged_pipeline";
        if (!visit(n.endpoints, staged ? StagedEndpoint : FixedEndpoint, path + "/endpoints")) {
            if (staged) visit(n.decls, Pipeline, path + "/decls");
            return;
        }
        if (!syntax) {
            if (staged) visit(n.decls, Pipeline, path + "/decls");
            return;
        }
        int inputs = 0, outputs = 0, iv = 0, ov = 0;
        constexpr auto validPair = "PIPELINE requires exactly one IVALID and one OVALID, or neither "
                                   "(request pipelines may omit OVALID)";
        set<string> requests;
        for (size_t i = 0; i < n.endpoints.size(); ++i) {
            const auto &ep = n.endpoints[i];
            inputs += ep.kind == "ireg";
            outputs += ep.kind == "oreg";
            iv += ep.kind == "ivalid";
            ov += ep.kind == "ovalid";
            if (ep.kind == "request_at" && !requests.insert(ep.attrs.at("name")).second)
                fail(IR_PIPE, path + "/endpoints/" + to_string(i) + "/name", "Duplicate PIPELINE REQUEST: " + ep.attrs.at("name"));
            if (ov > 1 && staged)
                fail(IR_STAGE, path + "/endpoints/" + to_string(i), "E_SP_NAME: multiple OVALID endpoints");
            if (iv > 1 || ov > 1)
                fail(IR_PIPE, path + "/endpoints/" + to_string(i), validPair);
        }
        if (staged) {
            if (n.decls.empty()) fail(IR_STAGE, path + "/decls", "E_SP_POS: expected at least one STAGE");
            // Effective boundaries can only be checked after WHEN selection.
            visit(n.decls, Pipeline, path + "/decls");
            return;
        }
        if (!n.attrs.contains("latency") && (requests.empty() || outputs || ov))
            fail(IR_PIPE, path + "/latency", "PIPELINE requires parameter 'latency'");
        if (requests.empty() && (!inputs || !outputs))
            fail(IR_PIPE, path + "/endpoints", "PIPELINE requires at least one IREG and one OREG");
        if (iv != ov && (requests.empty() || ov))
            fail(IR_PIPE, path + "/endpoints", validPair);
    }

    void node(const Node &n, Scope scope, const string &path) {
        VulErrorContextGuard context(identify(n.id, path));
        const auto &k = n.kind;
        const auto *shape = findKind(k);
        if (!shape) fail(IR_SCHEMA, path + "/kind", "unknown kind '" + k + "'");
        if (syntax && !(shape->scopes & scope)) {
            if (scope == Pipeline || scope == StagedEndpoint || scope == Stage || k == "stage" || k == "state" || k == "pipevar")
                fail(IR_STAGE, path, "E_SP_POS: misplaced " + k);
            if (scope == FixedEndpoint) fail(IR_PIPE, path, "invalid PIPELINE endpoint " + k);
            if ((scope == Flat || scope == Implementation) && (k == "interface" || k == "version" || k == "use_version"))
                fail(IR_VERSION, path, "invalid INTERFACE, USE_VERSION or VERSION order");
            if (scope == Implementation || scope == Public)
                fail(IR_SCOPE, path, "E_INTERFACE: " + k + " not allowed in this interface or implementation");
            fail(IR_SCOPE, path, k + " not allowed in this scope");
        }
        checkAttrs(n, *shape, draft ? path + "/attrs" : path, syntax);
        checkRecords(n, path, syntax, draft);
        checkConnections(n, path, syntax);
        checkBehavior(n, scope, path, syntax);
        if (k == "rom" && complete && !assets.contains(n.attrs.at("init")))
            fail(IR_IMPORT, path + "/init", "ROM must refer to an asset import");
        if (syntax && scope == StagedEndpoint && n.attrs.contains("ports"))
            fail(IR_STAGE, path + "/ports", "E_SP_POS: STAGED_PIPELINE prohibits ports");
        if (k == "stage") visit(n.states, Stage, path + "/states");
        else check(n.states.empty(), path + "/states", "unexpected states");
        if (k == "staged_pipeline" || k == "pipeline") pipeline(n, path);
        else check(n.endpoints.empty(), path + "/endpoints", "unexpected endpoints");
        if (k == "interface") visit(n.decls, Public, path + "/decls");
        else if (k == "version") visit(n.decls, Implementation, path + "/decls");
        else if (k == "when") visit(n.decls, scope, path + "/decls");
        else if (k != "staged_pipeline") check(n.decls.empty(), path + "/decls", "unexpected child declarations");
    }

    void module(const vector<Node> &nodes, const string &path, bool external) {
        size_t i = 0;
        if (!nodes.empty() && nodes.front().kind == "interface") {
            if (external) fail(IR_VERSION, path + "/0", "E_INTERFACE: Component simulation must declare its interface only in interface.vul");
            attempt([&] { node(nodes.front(), Wrapper, path + "/0"); });
            ++i;
        } else if (!external) {
            visit(nodes, Flat, path);
            return;
        }
        if (i < nodes.size() && nodes[i].kind == "use_version") {
            const string use = path + "/" + to_string(i);
            const auto &selector = nodes[i];
            bool valid = attempt([&] { node(selector, Wrapper, use); });
            set<string> versions;
            for (++i; i < nodes.size(); ++i) {
                const auto pos = path + "/" + to_string(i);
                valid &= attempt([&] {
                    if (nodes[i].kind != "version")
                        fail(IR_VERSION, pos, "A versioned module may only contain VERSION blocks after USE_VERSION");
                    node(nodes[i], Wrapper, pos);
                    const auto &version = nodes[i].attrs.at("name");
                    if (!versions.insert(version).second)
                        fail(IR_VERSION, pos + "/name", "Duplicate VERSION '" + version + "'");
                });
            }
            if (valid) {
                const auto &selected = selector.attrs.at("name");
                if (!versions.contains(selected))
                    fail(IR_VERSION, use + "/name", "USE_VERSION selects VERSION '" + selected + "', but no such VERSION block exists");
            }
        } else {
            for (; i < nodes.size(); ++i)
                attempt([&] { node(nodes[i], Implementation, path + "/" + to_string(i)); });
        }
    }

    void unit(const Unit &u, const string &path, bool external = false) {
        VulErrorContextGuard context(identify(u.id, path));
        const auto &k = u.kind;
        const bool named = k == "module" || k == "component_interface";
        check(named || k == "header" || k == "harness", path + "/kind", "unknown unit kind '" + k + "'");
        check(named ? name(u.name) : u.name.empty(), path + "/name", "invalid or unexpected unit name '" + u.name + "'");
        const auto requiresPath = path + (draft ? "/dependencies" : "/requires");
        check(k == "header" || u.dependencies.empty(), requiresPath, "only headers have dependencies");
        check(k == "harness" || u.actuals.empty(), path + "/actuals", "unexpected harness actuals");
        check(k == "harness" || u.includes.empty(), path + "/includes", "unexpected harness includes");
        if (k == "module") {
            if (!syntax) { visit(u.decls, Flat, path + "/decls"); return; }
            if (!modules.insert(u.name).second) fail(IR_ENTRY, path + "/name", "duplicate module " + u.name);
            module(u.decls, path + "/decls", external);
        } else if (k == "header") {
            set<string> deps;
            for (size_t i = 0; i < u.dependencies.size(); ++i) {
                const auto &d = u.dependencies[i];
                if (!id(d) || (syntax && (!deps.insert(d).second || d == u.id)))
                    fail(IR_HEADER, requiresPath + "/" + to_string(i), "invalid, self or duplicate header reference " + d);
            }
            visit(u.decls, Header, path + "/decls");
        } else if (k == "component_interface") {
            visit(u.decls, Public, path + "/decls");
        } else if (k == "harness") {
            harnesses.insert(u.id);
            checkStrings(u.includes, path + "/includes");
            for (size_t i = 0; i < u.includes.size(); ++i)
                check(u.includes[i].find_first_of("<>\r\n") == string::npos,
                      path + "/includes/" + to_string(i), "expected a bare system header name");
            checkBindings(u.actuals, path + "/actuals", true, syntax);
            if (!visit(u.decls, Harness, path + "/decls")) return;
            if (!syntax) return;
            bool simulation = false;
            set<std::pair<string, string>> ports;
            for (size_t i = 0; i < u.decls.size(); ++i) {
                const auto &decl = u.decls[i];
                if (decl.kind == "simulation") {
                    if (simulation) fail(IR_SCOPE, path + "/decls/" + to_string(i), "Multiple SIMULATION blocks are not allowed");
                    simulation = true;
                }
                if (decl.kind == "query" || decl.kind == "service" || decl.kind == "request") {
                    const auto &key = decl.attrs.at("name");
                    if (!ports.emplace(decl.kind, key).second)
                        fail(IR_SCOPE, path + "/decls/" + to_string(i) + "/name", "duplicate harness " + decl.kind + " " + key);
                }
            }
            if (!simulation) fail(IR_SCOPE, path + "/decls", "TestMain requires one SIMULATION block");
        }
    }
};

bool pointer(const string &field) {
    if (field.empty()) return true;
    if (field.front() != '/' || !text(field)) return false;
    for (size_t i = 0; i < field.size(); ++i) {
        if (field[i] != '~') continue;
        if (++i == field.size() || (field[i] != '0' && field[i] != '1')) return false;
    }
    return true;
}

void checkOrigins(const Origins &origins, Validator &validator) {
    const bool syntax = validator.syntax;
    // A rejected parent can hide descendants from the validation walk.
    // Include them when deciding whether an origin is genuinely dangling.
    set<string> skipped;
    if (syntax && validator.collector && !validator.collector->list.diagnostics.empty()) {
        visitElements(validator.collector->doc,[&](const Location &loc) {
            const auto &key = loc.node_id.empty() ? loc.unit_id : loc.node_id;
            if (!validator.ids.contains(key)) skipped.insert(key);
        });
    }
    for (const auto &[key, list] : origins) {
        const auto path = "/origins/" + pointerToken(key);
        if (!validator.attempt([&] {
            if (!id(key) || (syntax && !validator.ids.contains(key) && !skipped.contains(key)) || list.empty())
                fail(IR_ORIGIN, path, "invalid or unknown id, or empty origin list");
        })) continue;
        for (size_t i = 0; i < list.size(); ++i) validator.attempt([&] {
            const auto &[kind, uri, a, b, object, field] = list[i];
            const auto item = path + "/" + to_string(i);
            if (!text(uri)) fail(IR_ORIGIN, item + "/uri", "invalid origin URI");
            if (!pointer(field)) fail(IR_ORIGIN, item + "/field", "invalid origin pointer");
            if (kind == "text") {
                if (!object.empty()) fail(IR_ORIGIN, item + "/object", "unexpected text origin object");
                auto position = [&](const Position &pos, const string &where) {
                    if (pos.line < 0) fail(IR_ORIGIN, item + where + "/line", "invalid line number");
                    if (pos.column < 0) fail(IR_ORIGIN, item + where + "/column", "invalid column number");
                };
                position(a, "/start");
                position(b, "/end");
                if (syntax && std::tie(a.line, a.column) > std::tie(b.line, b.column))
                    fail(IR_ORIGIN, item + "/end", "origin ends before it starts");
            } else if (kind == "graph" || kind == "generated") {
                if (!text(object)) fail(IR_ORIGIN, item + "/object", "invalid origin object");
                if (a.line || a.column) fail(IR_ORIGIN, item + "/start", "unexpected start position");
                if (b.line || b.column) fail(IR_ORIGIN, item + "/end", "unexpected end position");
            } else fail(IR_ORIGIN, item + "/kind", "unknown origin kind");
        });
    }
}

} // namespace

vector<size_t> headerOrder(const Document &doc) {
    map<string, size_t> headers;
    for (size_t i = 0; i < doc.units.size(); ++i) {
        const auto &u = doc.units[i];
        if (u.kind == "header") headers.emplace(u.id, i);
    }
    vector<vector<size_t>> users(doc.units.size());
    vector<size_t> pending(doc.units.size());
    set<size_t> ready;
    for (const auto &[key, i] : headers) {
        const auto &deps = doc.units[i].dependencies;
        pending[i] = deps.size();
        if (deps.empty()) ready.insert(i);
        for (size_t j = 0; j < deps.size(); ++j) {
            const auto &d = deps[j];
            auto dep = headers.find(d);
            if (dep == headers.end()) fail(IR_HEADER, "/units/" + to_string(i) + "/requires/" + to_string(j),
                                           "unknown header '" + d + "'");
            users[dep->second].push_back(i);
        }
    }
    vector<size_t> order;
    while (!ready.empty()) {
        const auto i = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(i);
        for (const auto target : users[i])
            if (!--pending[target]) ready.insert(target);
    }
    if (order.size() != headers.size()) {
        // Each remaining header depends on another pending one. Follow
        // these edges to report a reference that actually closes a cycle.
        size_t i = std::find_if(pending.begin(), pending.end(), [](size_t n) { return n != 0; }) - pending.begin();
        set<size_t> seen;
        while (seen.insert(i).second) {
            const auto &deps = doc.units[i].dependencies;
            for (size_t j = 0; j < deps.size(); ++j) {
                const auto target = headers.at(deps[j]);
                if (!pending[target]) continue;
                if (seen.contains(target))
                    fail(IR_HEADER, "/units/" + to_string(i) + "/requires/" + to_string(j),
                         "Cycle detected in header include graph");
                i = target;
                break;
            }
        }
    }
    return order;
}

void validateUnit(const Unit &unit, bool external_interface, const Origins *origins) {
    try {
        Validator{origins, Level::UnitSyntax}.unit(unit, "", external_interface);
    } catch (ValidationError &error) {
        // Standalone paths are relative to the unit. A project may later
        // provide the enclosing document to diagnose().
        error.detail.unit_id = unit.id;
        throw;
    }
}

namespace {
void validateSource(const Unit &unit, const string &sourceKey, Level level, bool external, const Origins *origins) {
    try {
        Validator{origins,level}.unit(unit,"",external);
    } catch (ValidationError &error) {
        // Resolve the path only against this unit. Even a matching unit and
        // node ID in the caller's document belongs to a different namespace.
        auto &status=error.detail;
        status.sourceKey=sourceKey;
        status.unit_id=unit.id;
        if (level==Level::Format) status.phase=Phase::Format;
        const auto &path=status.path;
        size_t depth=0;
        visitUnitNodes(unit,[&](const Location &loc) {
            const auto &base=loc.path;
            if (base.size()>depth && path.starts_with(base) &&
                (path.size()==base.size() || path[base.size()]=='/')) {
                depth=base.size();
                status.node_id=loc.node_id;
            }
        });
        status.path.erase(0,depth);
        throw;
    }
}

} // namespace

void validateSourceUnit(const Unit &unit, const string &sourceKey, bool external, const Origins *origins) {
    validateSource(unit,sourceKey,Level::UnitSyntax,external,origins);
}

void detail::validateSourceFormat(const Unit &unit, const string &sourceKey) {
    validateSource(unit,sourceKey,Level::Format,false,nullptr);
}

namespace {
void validateDocument(const Document &doc, Level level, Collector *collector = nullptr) {
    Validator validator{&doc.origins, level};
    validator.collector = collector;
    validator.attempt([&] { check(doc.format == "VULIR", "/format", "expected VULIR"); });
    validator.attempt([&] { check(doc.version == "0.1", "/version", "unsupported VULIR version"); });
    validator.attempt([&] { check(doc.dialect == "vulcpp-0.1", "/dialect", "unsupported VULIR dialect"); });
    validator.attempt([&] { if (validator.syntax) check(!doc.units.empty(), "/units", "document must have at least one unit"); });
    map<string, string> slots;
    for (size_t i = 0; i < doc.imports.size(); ++i) {
        validator.attempt([&] {
            const auto &[kind, slot] = doc.imports[i];
            const auto path = "/imports/" + to_string(i);
            if (kind != "asset" && kind != "component" && kind != "library")
                fail(IR_IMPORT, path + "/kind", "unknown import kind");
            if (!id(slot)) fail(IR_IMPORT, path + "/slot", "invalid import slot '" + slot + "'");
            auto [previous, unique] = slots.emplace(slot, path + "/slot");
            if (!unique) fail(IR_IMPORT, path + "/slot", "duplicate import slot '" + slot + "'", previous->second);
            if (kind == "asset") validator.assets.insert(slot);
        });
    }
    bool validUnits = true;
    for (size_t i = 0; i < doc.units.size(); ++i)
        validUnits &= validator.attempt([&] { validator.unit(doc.units[i], "/units/" + to_string(i)); });
    if (validator.syntax && validUnits) validator.attempt([&] { headerOrder(doc); });
    if (doc.entry && validUnits) validator.attempt([&] {
        if (!name(doc.entry->top) || (validator.syntax && !validator.modules.contains(doc.entry->top)))
            fail(IR_ENTRY, "/entry/top", "unknown module '" + doc.entry->top + "'");
        if (doc.entry->harness && (!id(*doc.entry->harness) ||
                                  (validator.syntax && !validator.harnesses.contains(*doc.entry->harness))))
            fail(IR_ENTRY, "/entry/harness", "unknown harness '" + *doc.entry->harness + "'");
    });
    checkOrigins(doc.origins,validator);
}

Diagnostic inspect(const Document &doc, Level level) noexcept {
    try {
        validateDocument(doc, level);
        return {};
    } catch (const std::exception &error) {
        auto result = diagnose(doc, error);
        if (level == Level::Format || level == Level::Draft) result.phase = Phase::Format;
        return result;
    } catch (...) {
        return failure(IR_INTERNAL, {});
    }
}

// The elaborator already records the innermost declaration or binding as
// a context frame. Human-readable exception messages contain arbitrary code.
Location contextLocation(const Document &doc, const VulException &error) {
    const auto &stack = error.getContext();
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        for (std::string_view prefix : {"VULIR ", "binding interface ", "binding "}) {
            if (!it->starts_with(prefix)) continue;
            auto tail = std::string_view(*it).substr(prefix.size());
            auto loc = locate(doc, string(tail.substr(0, tail.find(' '))));
            if (!loc.path.empty()) return loc;
            break;
        }
    }
    return {};
}

Diagnostic structuralDiagnostic(const Document &doc, const ValidationError &error) {
    Diagnostic result = error.detail;
    if (!result.sourceKey.empty()) return result;
    if (result.path.empty() && result.unit_id.empty()) {
        auto location = contextLocation(doc, error);
        result.path = std::move(location.path);
        result.unit_id = std::move(location.unit_id);
        result.node_id = std::move(location.node_id);
        return result;
    }
    if (!result.unit_id.empty() && !result.path.starts_with("/units/")) {
        for (size_t i = 0; i < doc.units.size(); ++i) {
            if (doc.units[i].id != result.unit_id) continue;
            const auto base = "/units/" + to_string(i);
            result.path = base + result.path;
            for (auto &related : result.related) related = base + related;
            break;
        }
    }
    constexpr std::string_view origins = "/origins/";
    if (result.path.starts_with(origins)) {
        const auto tail = std::string_view(result.path).substr(origins.size());
        auto owner = locate(doc, string(tail.substr(0, tail.find('/'))));
        result.unit_id = std::move(owner.unit_id);
        result.node_id = std::move(owner.node_id);
        return result;
    }
    if (result.path.starts_with("/units/")) {
        // Match the longest whole-element prefix, including for duplicate
        // IDs where a lookup by identifier would be ambiguous.
        size_t depth = 0;
        visitElements(doc, [&](const Location &loc) {
            const auto size = loc.path.size();
            if (size > depth && result.path.starts_with(loc.path) &&
                (size == result.path.size() || result.path[size] == '/')) {
                result.unit_id = loc.unit_id;
                result.node_id = loc.node_id;
                depth = size;
            }
        });
    }
    return result;
}
} // namespace

[[noreturn]] void raiseDiagnostic(Diagnostic error) {
    throw ValidationError(std::move(error));
}

[[noreturn]] void rethrowWithSource(const SourceRef &source, const string &suffix) {
    // An external unit alone is enough to rule out local ID lookup.
    if (source.nodeId.empty() && source.sourceKey.empty()) throw;
    try {
        throw;
    } catch (const LocatedError &) {
        throw;
    } catch (ValidationError &error) {
        auto &d = error.detail;
        if (!source.sourceKey.empty() && d.sourceKey.empty() && d.unit_id.empty()) {
            d.sourceKey = source.sourceKey;
            d.unit_id = source.unitId;
            d.node_id = source.nodeId;
        }
        throw;
    } catch (const VulException &e) {
        throw LocatedError(e,source,suffix);
    } catch (const std::out_of_range &e) {
        throw LocatedError(VulException(e.what()),source,suffix);
    }
}

Diagnostic diagnose(const Document &doc, const std::exception &error, ErrorCode fallback) noexcept {
    try {
        if (auto located = dynamic_cast<const LocatedError *>(&error)) {
            const auto &ref = located->source;
            string base;
            if (ref.sourceKey.empty()) {
                auto owner = locate(doc,ref.nodeId);
                if (owner.unit_id==ref.unitId) base = owner.path;
            }
            auto result = failure(fallback,error.what(),base+located->suffix,ref.unitId,ref.nodeId);
            for (const auto &path : located->related) result.related.push_back(base+path);
            result.sourceKey = ref.sourceKey;
            return result;
        }
        if (auto detail = dynamic_cast<const ValidationError *>(&error)) {
            auto result = structuralDiagnostic(doc, *detail);
            if (result.phase == Phase::Operation) {
                if (fallback == IR_SEMANTIC) result.phase = Phase::Semantics;
                if (fallback == IR_GENERATION || fallback == IR_IO) result.phase = Phase::Generation;
            }
            return result;
        }
        Location owner;
        if (auto legacy = dynamic_cast<const VulException *>(&error))
            owner = contextLocation(doc, *legacy);
        return failure(fallback, error.what(), std::move(owner.path),
                       std::move(owner.unit_id), std::move(owner.node_id));
    } catch (...) {
        return failure(IR_INTERNAL, {});
    }
}

DiagnosticList checkAll(const Document &doc, CheckLevel level, size_t limit) {
    if (!limit) return {{failure(IR_SCHEMA,"Diagnostic limit must be positive")}};
    if (level!=CheckLevel::Format && level!=CheckLevel::Syntax)
        return {{failure(IR_UNSUPPORTED,"Use analyze for semantic checks")}};
    Collector collector{doc,limit,level==CheckLevel::Format ? Level::Format : Level::DocumentSyntax};
    try {
        try { validateDocument(doc,collector.level,&collector); }
        catch (const std::exception &error) { collector.add(error); }
    } catch (const LimitReached &) {}
    return std::move(collector.list);
}

bool validId(const string &value) { return id(value); }
bool validName(const string &value) { return name(value); }

void validate(const Document &doc) {
    validateDocument(doc, Level::DocumentSyntax);
}

Diagnostic checkFormat(const Document &doc) noexcept {
    return inspect(doc, Level::Format);
}

Diagnostic detail::checkDraftFormat(const Document &doc) noexcept {
    auto result = inspect(doc, Level::Draft);
    if (!result.ok()) {
        result.path.insert(0,"/document");
        for (auto &path : result.related) path.insert(0,"/document");
    }
    return result;
}

Diagnostic checkSyntax(const Document &doc) noexcept {
    return inspect(doc, Level::DocumentSyntax);
}

} // namespace vulir
