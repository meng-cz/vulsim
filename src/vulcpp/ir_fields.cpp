#include "ir_fields.hpp"

#include "common.hpp"
#include "stringop.hpp"

#include <json/json.hpp>
#include <set>
#include <utility>

namespace vulcpp {
namespace {
using namespace vulir;
using cppparse::MacroEntry;
using stringop::trim;

Child readChild(const string &text) {
    auto i = text.find('[');
    Child child{trim(text.substr(0, i))};
    while (i < text.size()) {
        if (text[i] != '[') throw VulException("Invalid instance expression: '" + text + "'");
        const auto begin = ++i;
        int depth = 1;
        for (; i < text.size() && depth; ++i) {
            if (text[i] == '[') ++depth;
            if (text[i] == ']') --depth;
        }
        if (depth) throw VulException("Unmatched '[' in instance expression: '" + text + "'");
        child.indices.push_back(trim(text.substr(begin, i - begin - 1)));
        if (child.indices.back().empty()) throw VulException("Empty array index expression");
        i = stringop::skip_spaces(text, i);
    }
    return child;
}

AsyncRef readAsyncRef(const string &text) {
    auto dot = text.rfind('.');
    if (dot == string::npos) return {trim(text)};
    return {trim(text.substr(dot + 1)), readChild(text.substr(0, dot))};
}

void readConnect(Node &node, const MacroEntry &e) {
    const auto &a = e.args;
    if (node.kind == "connect_async") {
        if (e.has_body || a.size() < 2 || a.size() > 4)
            throw VulException("CONNECT_ASYNCQUEUE expects child.port, queue.enq/queue.deq or parent port");
        node.left = readAsyncRef(a.size() == 2 ? a[0] : a[0] + "." + a[1]);
        node.right = readAsyncRef(a.size() == 4 ? a[2] + "." + a[3] : a.back());
        return;
    }
    auto &mode = node.attrs["mode"];
    if (e.name == "CONNECT_CR_CS") mode = "cr_cs";
    else if (e.name == "CONNECT_S_CS") mode = "s_cs";
    else if (e.name == "CONNECT_CR_S") mode = "cr_s";
    else mode = "cr_r";
    node.from = mode == "s_cs" ? Endpoint{a.at(0)} : Endpoint{a.at(1), readChild(a.at(0))};
    node.to = Endpoint{a.back()};
    if (mode == "cr_cs" || mode == "s_cs") node.to->child = readChild(a[a.size() - 2]);
}

void readSignature(Node &node, const vector<string> &args, size_t start) {
    for (size_t i = start; i < args.size(); ++i) {
        const auto &arg = args[i];
        if (!arg.starts_with("ARG(") && !arg.starts_with("RESP(")) continue;
        const size_t split = arg.find_last_of(" \t\r\n");
        if (split == string::npos) throw VulException("invalid argument declaration '" + arg + "'");
        const auto tag = trim(arg.substr(0, split));
        const bool input = tag.starts_with("ARG(");
        const size_t begin = input ? 4 : 5;
        if (tag.size() <= begin + 1 || tag.back() != ')')
            throw VulException("invalid argument type tag '" + tag + "'");
        node.fields.push_back({input ? "arg" : "resp", trim(arg.substr(split + 1)),
                               trim(tag.substr(begin, tag.size() - begin - 1))});
    }
}

void readBindings(Node &node, const vector<string> &args) {
    for (size_t i = 2; i < args.size(); ++i) {
        auto attr = parseKeyValueArg(args[i]);
        if (!attr) throw VulException("E_ARG: malformed argument: " + args[i]);
        const auto &[key, value] = *attr;
        const auto open = key.find('(');
        if (open == string::npos) continue;
        auto name = key.substr(open + 1, key.size() - open - 2);
        if (key.starts_with("TYPE(")) node.bindings.push_back({name, "type", value});
        else if (key.starts_with("OPTION(")) node.bindings.push_back({name, "option", value});
        else if (auto axis = parseCoordinateBindingValue(value)) node.bindings.push_back({name, "coord", *axis});
        else node.bindings.push_back({name, "param", value});
    }
}

Member parseMemberDeclaration(const string &decl) {
    auto strip_trailing_dims = [](string &part, vector<string> &dims) {
        vector<string> reversed_dims;
        size_t end = part.size();
        while (end > 0) {
            while (end > 0 && std::isspace(static_cast<unsigned char>(part[end - 1]))) {
                --end;
            }
            if (end == 0 || part[end - 1] != ']') {
                break;
            }

            size_t i = end - 1;
            int depth = 1;
            while (i > 0) {
                --i;
                if (part[i] == ']') {
                    ++depth;
                } else if (part[i] == '[') {
                    --depth;
                    if (depth == 0) {
                        break;
                    }
                }
            }
            if (depth != 0) {
                throw VulException("Invalid member declaration: missing '[' in " + part);
            }

            string dim_expr = part.substr(i + 1, end - i - 2);
            stringop::trim_inplace(dim_expr);
            if (dim_expr.empty()) {
                throw VulException("Invalid member declaration: empty dimension in " + part);
            }
            reversed_dims.push_back(std::move(dim_expr));
            end = i;
        }

        part = part.substr(0, end);
        stringop::trim_inplace(part);

        dims.insert(dims.end(), reversed_dims.rbegin(), reversed_dims.rend());
    };

    string s = decl;
    stringop::trim_inplace(s);
    if (!s.empty() && s.back() == ';') {
        s.pop_back();
        stringop::trim_inplace(s);
    }
    if (s.empty()) {
        throw VulException("Invalid member declaration: empty declaration");
    }

    int square_depth = 0;
    size_t split_pos = string::npos;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '[') {
            ++square_depth;
        } else if (c == ']') {
            if (square_depth == 0) {
                throw VulException("Invalid member declaration: unmatched ']' in " + s);
            }
            --square_depth;
        } else if (std::isspace(static_cast<unsigned char>(c)) && square_depth == 0) {
            split_pos = i;
        }
    }
    if (square_depth != 0 || split_pos == string::npos) {
        throw VulException("Invalid member declaration: expected `type name` form in " + s);
    }

    size_t right_start = split_pos;
    while (right_start < s.size() && std::isspace(static_cast<unsigned char>(s[right_start]))) {
        ++right_start;
    }
    if (right_start >= s.size()) {
        throw VulException("Invalid member declaration: missing member name in " + s);
    }

    Member out;
    out.type = s.substr(0, split_pos);
    out.name = s.substr(right_start);
    stringop::trim_inplace(out.type);
    stringop::trim_inplace(out.name);
    if (out.type.empty() || out.name.empty()) {
        throw VulException("Invalid member declaration: missing type or name in " + s);
    }

    strip_trailing_dims(out.type, out.dims);
    strip_trailing_dims(out.name, out.dims);
    if (out.type.empty() || out.name.empty()) {
        throw VulException("Invalid member declaration: missing type or name in " + s);
    }

    for (char c : out.name) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '[' || c == ']') {
            throw VulException("Invalid member declaration: bad member name `" + out.name + "`");
        }
    }
    return out;
}

void readBundle(Node &node, const MacroEntry &e) {
    if (!e.has_body) throw VulException(e.name + " requires a body");
    string text;
    for (const auto &line : e.body) text += line + "\n";
    if (node.kind == "struct") {
        for (const auto &decl : stringop::split(text, ';')) {
            if (trim(decl).empty()) continue;
            node.members.push_back(parseMemberDeclaration(decl));
        }
    } else {
        for (const auto &item : splitTopLevelCsv(text)) {
            if (item.empty()) continue;
            const auto eq = item.find('=');
            EnumItem member{trim(item.substr(0, eq))};
            if (member.name.empty()) throw VulException("ENUM member name cannot be empty");
            if (eq != string::npos) member.value = trim(item.substr(eq + 1));
            node.enum_items.push_back(std::move(member));
        }
    }
}

KeyHash readHash(const string &value, const MacroEntry &e) {
    if (!value.starts_with("KeyHash(") || value.back() != ')' ||
        value.find_first_of("\n\r;") != string::npos)
        throw VulException("Expected single-line KeyHash(integer_type, expression)");
    auto hash = cppparse::parseMacroFragment(value, e.pos);
    if (hash.args.size() != 2 || hash.args[0].empty() || hash.args[1].empty() || hash.has_body)
        throw VulException("Expected KeyHash(integer_type, expression)");
    return {hash.args[0], hash.args[1]};
}
} // namespace

void readFields(Node &node, const MacroEntry &e) {
    const auto &kind = node.kind;
    const auto &args = e.args;
    if (kind == "connect" || kind == "connect_async") return readConnect(node, e);
    if (kind == "use_child_query" || kind == "use_child_service") {
        node.child = readChild(args.at(0));
        node.attrs["port"] = args.at(1);
        node.attrs["alias"] = args.at(2);
        if (kind == "use_child_query") node.attrs["type"] = args.at(3);
        else readSignature(node, args, 3);
        const size_t tail = kind == "use_child_query" ? 4 : 3;
        if (args.size() > tail && args[tail].starts_with("dims=")) node.attrs["dims"] = args[tail].substr(5);
    } else if (kind == "request" || kind == "service") {
        readSignature(node, args, 1);
    } else if (kind == "instance" || kind == "module_alias") {
        readBindings(node, args);
    } else if (kind == "struct" || kind == "enum") {
        readBundle(node, e);
    } else if (kind == "require") {
        auto &message = node.attrs.at("message");
        if (message.starts_with('"')) {
            auto text = nlohmann::json::parse(message, nullptr, false);
            if (!text.is_string()) throw VulException("REQUIRE expects a quoted message");
            message = text.get<string>();
        }
    }
    if (auto dims = node.attrs.extract("dims")) appendDimList(node.dims.emplace(), dims.mapped());
    if (auto hash = node.attrs.extract("hash")) node.hash = readHash(hash.mapped(), e);
}

void resolveAsyncRefs(vector<Node> &decls) {
    // Each version has an independent scope. A conditional queue belongs to
    // its enclosing implementation scope regardless of the eventual binding.
    std::set<string> queues;
    auto collect = [&](auto &self, const vector<Node> &nodes) -> void {
        for (const auto &node : nodes) {
            if (node.kind == "async_queue") queues.insert(node.attrs.at("name"));
            if (node.kind == "when") self(self, node.decls);
        }
    };
    collect(collect, decls);
    // Sibling WHENs can use the same name for a queue and a child. Within
    // a branch, a direct declaration determines how its references are read.
    auto visit = [&](auto &self, vector<Node> &nodes, std::set<string> visible) -> void {
        for (const auto &node : nodes) {
            if (node.kind == "instance") visible.erase(node.attrs.at("name"));
            if (node.kind == "async_queue") visible.insert(node.attrs.at("name"));
        }
        for (auto &node : nodes) {
            if (node.kind == "version") resolveAsyncRefs(node.decls);
            if (node.kind == "when") self(self, node.decls, visible);
            if (node.kind != "connect_async") continue;
            for (auto *ref : {&node.left.value(), &node.right.value()}) {
                if (!ref->child || !ref->child->indices.empty() || !visible.contains(ref->child->name)) continue;
                ref->queue = std::move(ref->child->name);
                ref->child.reset();
                ref->side = std::exchange(ref->port, {});
            }
        }
    };
    visit(visit, decls, std::move(queues));
}
} // namespace vulcpp
