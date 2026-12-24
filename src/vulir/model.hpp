#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// VULIR 0.1, vulcpp-0.1. This header intentionally depends only on the STL.
// All expressions (including dimensions and selectors) retain their spelling.
// Vector order is semantic. Coordinates are optional, never used for ordering.
namespace vulir {
using std::string;
using std::vector;
using std::optional;

struct Code {
    string text;
    string lang = "vulcpp";
};
struct Member { string name, type; vector<string> dims; };
struct EnumItem { string name; optional<string> value; };
struct Field { string role, name, type; };
struct Binding { string name, form, value; };
struct Child { string name; vector<string> indices; };
struct Endpoint { string port; optional<Child> child; };
struct AsyncRef { string port; optional<Child> child; string queue, side; };
struct KeyHash { string type, expr; };

struct Node {
    string kind, id;
    // Named string attributes from Appendix A (name, type, default, ...).
    // Omitted attributes stay absent, including inferred latency. ROM init
    // is an asset slot. Only wire.init is a Code.
    std::map<string, string> attrs;
    optional<bool> handshake, debug;
    optional<vector<string>> dims;
    vector<Field> fields;
    vector<Binding> bindings;
    vector<Member> members;
    vector<EnumItem> enum_items;
    vector<string> items;
    optional<KeyHash> hash;
    optional<Child> child;
    optional<Endpoint> from, to;
    optional<AsyncRef> left, right;
    optional<Code> body, reset, init;
    vector<Node> decls, endpoints, states;
};

struct Unit {
    string kind, id, name;
    vector<Node> decls;
    vector<string> dependencies; // header.requires
    vector<Binding> actuals;
    vector<string> includes;
};

struct Position { int32_t line = 0, column = 0; };
struct Origin {
    string kind, uri;
    Position start, end;
    string object, field;
};
struct Entry { string top; optional<string> harness; };
struct Import { string kind, slot; };
struct Document {
    vector<Unit> units;
    optional<Entry> entry;
    vector<Import> imports;
    std::map<string, vector<Origin>> origins;
    string format = "VULIR", version = "0.1", dialect = "vulcpp-0.1";
};
} // namespace vulir
