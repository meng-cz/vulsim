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
    bool operator==(const Code &) const = default;
};
struct Member { string name, type; vector<string> dims; bool operator==(const Member &) const = default; };
struct EnumItem { string name; optional<string> value; bool operator==(const EnumItem &) const = default; };
struct Field { string role, name, type; bool operator==(const Field &) const = default; };
struct Binding { string name, form, value; bool operator==(const Binding &) const = default; };
struct Child { string name; vector<string> indices; bool operator==(const Child &) const = default; };
struct Endpoint { string port; optional<Child> child; bool operator==(const Endpoint &) const = default; };
struct AsyncRef { string port; optional<Child> child; string queue, side; bool operator==(const AsyncRef &) const = default; };
struct KeyHash { string type, expr; bool operator==(const KeyHash &) const = default; };

enum class ChildList { Decls, Endpoints, States };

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
    bool operator==(const Node &) const = default;
};

struct Unit {
    string kind, id, name;
    vector<Node> decls;
    vector<string> dependencies; // header.requires
    vector<Binding> actuals;
    vector<string> includes;
    bool operator==(const Unit &) const = default;
};

struct Position { int32_t line = 0, column = 0; bool operator==(const Position &) const = default; };
struct Origin {
    string kind, uri;
    Position start, end;
    string object, field;
    bool operator==(const Origin &) const = default;
};
struct Entry { string top; optional<string> harness; bool operator==(const Entry &) const = default; };
struct Import { string kind, slot; bool operator==(const Import &) const = default; };
struct Document {
    vector<Unit> units;
    optional<Entry> entry;
    vector<Import> imports;
    std::map<string, vector<Origin>> origins;
    string format = "VULIR", version = "0.1", dialect = "vulcpp-0.1";
    bool operator==(const Document &) const = default;
};
} // namespace vulir
