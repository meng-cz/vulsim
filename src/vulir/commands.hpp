#pragma once
#include "input.hpp"
#include <limits>
#include <variant>

namespace vulir {
// Commands are values. A fresh handler belongs to one execution in one project.
struct VulOperation {
    virtual ~VulOperation() = default;
};

enum class ChildList { Decls, Endpoints, States };
inline constexpr size_t append = std::numeric_limits<size_t>::max();

// The tag gives each command its own dispatch identity, even for identical payloads.
template<class Tag, class T> struct Command final : VulOperation {
    T value;
    explicit Command(T value) : value(std::move(value)) {}
};

// Projections and patches share the scalar/record fields of the declaration
// model. Absent optional fields have no entry. Child lists use tree commands.
using FieldValue = std::variant<string, bool, vector<string>, Code, Child, Endpoint, AsyncRef, KeyHash,
                                vector<Field>, vector<Member>, vector<Binding>, vector<EnumItem>>;
using FieldMap = std::map<string, FieldValue>;
using IdMap = std::map<string, string>;
struct Rows { vector<FieldMap> items; };
struct NodeLocation {
    string unitId, parentId;
    ChildList list;
    size_t index;
};
struct Statistics {
    size_t units = 0, modules = 0, nodes = 0, resources = 0, imports = 0, assets = 0;
    std::map<string, size_t> byKind;
};

struct ListUnits final : VulOperation {
    string kind;
    vector<string> fields;
    explicit ListUnits(string kind = {}) : kind(std::move(kind)) {}
};
struct ListNodes : VulOperation {
    string parentId;
    vector<string> kinds, fields;
    bool recursive = false;
    size_t maxDepth = append;
    explicit ListNodes(string parentId = {}) : parentId(std::move(parentId)) {}
};
struct GetChildren final : ListNodes { using ListNodes::ListNodes; };
struct FindByName final : ListNodes {
    string name;
    FindByName(string parent, string name) : ListNodes(std::move(parent)), name(std::move(name)) { recursive = true; }
};
struct FindByKind final : ListNodes {
    FindByKind(string parent, string kind) : ListNodes(std::move(parent)) {
        kinds.push_back(std::move(kind));
        recursive = true;
    }
};
struct GetFields final : VulOperation {
    string id;
    vector<string> fields;
    GetFields(string id, vector<string> fields) : id(std::move(id)), fields(std::move(fields)) {}
};
using GetParent = Command<struct GetParentTag, string>;
using GetLocation = Command<struct GetLocationTag, string>;
struct GetNodes final : VulOperation {
    vector<string> ids, fields;
    explicit GetNodes(vector<string> ids, vector<string> fields = {})
        : ids(std::move(ids)), fields(std::move(fields)) {}
};
struct ListImports final : VulOperation {};
struct GetStatistics final : VulOperation {};

struct PatchNode : VulOperation {
    string id;
    FieldMap set;
    vector<string> unset;
    explicit PatchNode(string id, FieldMap set = {}, vector<string> unset = {})
        : id(std::move(id)), set(std::move(set)), unset(std::move(unset)) {}
};
struct PatchUnit final : PatchNode { using PatchNode::PatchNode; };
struct SetAttribute final : PatchNode {
    SetAttribute(string id, string key, FieldValue value);
};
struct UnsetAttribute final : PatchNode {
    UnsetAttribute(string id, string key);
};
struct SetCode final : PatchNode {
    SetCode(string id, string field, string text, string lang = "vulcpp");
};
struct SetDimensions : PatchNode {
    SetDimensions(string id, vector<string> dims) : PatchNode(std::move(id), {{"dims", std::move(dims)}}) {}
    SetDimensions(string id, std::nullopt_t) : PatchNode(std::move(id), {}, {"dims"}) {}
};
using FieldRecord = std::variant<Field, Member>;
struct InsertField final : VulOperation {
    string id;
    FieldRecord field;
    size_t index;
    InsertField(string id, FieldRecord field, size_t index = append)
        : id(std::move(id)), field(std::move(field)), index(index) {}
};
struct UpdateField final : VulOperation {
    string id;
    size_t index;
    FieldRecord field;
    UpdateField(string id, size_t index, FieldRecord field)
        : id(std::move(id)), index(index), field(std::move(field)) {}
};
struct RemoveField final : VulOperation {
    string id;
    size_t index;
    RemoveField(string id, size_t index) : id(std::move(id)), index(index) {}
};
struct MoveField final : VulOperation {
    string id;
    size_t from, to;
    MoveField(string id, size_t from, size_t to) : id(std::move(id)), from(from), to(to) {}
};

// Indices describe the final order. A relative anchor must be a sibling
// in the destination list.
struct Placement {
    size_t index = append;
    string anchor;
    bool after = false;
    Placement(size_t index = append) : index(index) {}
};
inline Placement Before(string id) { Placement p; p.anchor = std::move(id); return p; }
inline Placement After(string id) { auto p = Before(std::move(id)); p.after = true; return p; }
struct MoveNode final : VulOperation {
    string id, parentId;
    Placement where;
    ChildList list;
    MoveNode(string id, string parent, Placement where = {}, ChildList list = ChildList::Decls)
        : id(std::move(id)), parentId(std::move(parent)), where(std::move(where)), list(list) {}
};
struct MoveUnit final : VulOperation {
    string id;
    Placement where;
    MoveUnit(string id, Placement where) : id(std::move(id)), where(std::move(where)) {}
};
struct CloneNode final : VulOperation {
    string id, newId, parentId;
    Placement where;
    optional<ChildList> list;
    explicit CloneNode(string id, string newId = {}, string parent = {}, Placement where = {},
                       optional<ChildList> list = {})
        : id(std::move(id)), newId(std::move(newId)), parentId(std::move(parent)), where(std::move(where)), list(list) {}
};
struct CloneUnit final : VulOperation {
    string id, newId, name;
    explicit CloneUnit(string id, string newId = {}, string name = {})
        : id(std::move(id)), newId(std::move(newId)), name(std::move(name)) {}
};
struct InsertBefore final : VulOperation {
    string anchor;
    Node node;
    InsertBefore(string anchor, Node node) : anchor(std::move(anchor)), node(std::move(node)) {}
};
struct InsertAfter final : VulOperation {
    string anchor;
    Node node;
    InsertAfter(string anchor, Node node) : anchor(std::move(anchor)), node(std::move(node)) {}
};
struct ReplaceSubtree final : VulOperation {
    string id;
    Node node;
    ReplaceSubtree(string id, Node node) : id(std::move(id)), node(std::move(node)) {}
};
inline Node When(string expr, string id = {}) {
    return {"when", std::move(id), {{"expr", std::move(expr)}}};
}
struct WrapNodes final : VulOperation {
    vector<string> ids;
    Node wrapper;
    WrapNodes(vector<string> ids, Node wrapper) : ids(std::move(ids)), wrapper(std::move(wrapper)) {}
};
using UnwrapNode = Command<struct UnwrapNodeTag, string>;

// The relation describes a declaration, never an expanded array element.
struct Reference {
    string source, target, relation, side;
    vector<string> indices;
    bool uncertain = false;
};
struct ReferenceIssue { string source, symbol, reason; };
struct References {
    string coverage = "structural";
    bool complete = true;
    vector<string> ids;
    vector<Reference> edges;
    vector<ReferenceIssue> issues;
    // Raw ends remain available even when peer declarations are missing.
    optional<Endpoint> from, to;
    optional<AsyncRef> left, right;
};
using FindReferences = Command<struct FindReferencesTag, string>;
using GetDependencies = Command<struct GetDependenciesTag, string>;
using GetDependents = Command<struct GetDependentsTag, string>;
using GetModuleInstances = Command<struct GetModuleInstancesTag, string>;
using GetConnectionEndpoints = Command<struct GetConnectionEndpointsTag, string>;
using GetRelatedConnections = Command<struct GetRelatedConnectionsTag, string>;
struct GetReferencedAssets final : VulOperation {
    string scope;
    explicit GetReferencedAssets(string scope = {}) : scope(std::move(scope)) {}
};
struct GetDependencyGraph final : VulOperation {
    string scope;
    explicit GetDependencyGraph(string scope = {}) : scope(std::move(scope)) {}
};

inline Endpoint ChildPort(string instance, string port, vector<string> indices = {}) {
    return {std::move(port), Child{std::move(instance),std::move(indices)}};
}
inline Endpoint LocalPort(string name) { return {std::move(name), {}}; }
inline AsyncRef AsyncPort(Endpoint endpoint) { return {std::move(endpoint.port),std::move(endpoint.child)}; }
inline AsyncRef QueueEnd(string queue, string side) { return {{},{},std::move(queue),std::move(side)}; }
enum class LocalTarget { Infer, Request, Service };
struct Connect final : VulOperation {
    string parentId, id;
    optional<Endpoint> from, to;
    LocalTarget target;
    // Short form is available only when the named children identify one scope.
    Connect(Endpoint from, Endpoint to) : from(std::move(from)), to(std::move(to)), target(LocalTarget::Infer) {}
    Connect(string parent, string id, optional<Endpoint> from, optional<Endpoint> to,
            LocalTarget target = LocalTarget::Infer)
        : parentId(std::move(parent)), id(std::move(id)), from(std::move(from)), to(std::move(to)), target(target) {}
};
struct ConnectAsync final : VulOperation {
    string parentId, id;
    optional<AsyncRef> left, right;
    ConnectAsync(string parent, string id, optional<AsyncRef> left, optional<AsyncRef> right)
        : parentId(std::move(parent)), id(std::move(id)), left(std::move(left)), right(std::move(right)) {}
};
using ConnectionEnd = std::variant<Endpoint,AsyncRef,std::nullopt_t>;
struct SourceEnd { ConnectionEnd value; };
struct Target { ConnectionEnd value; };
struct Reconnect final : VulOperation {
    string id;
    optional<ConnectionEnd> from, to;
    LocalTarget target = LocalTarget::Infer;
    Reconnect(string id, SourceEnd source) : id(std::move(id)), from(std::move(source.value)) {}
    Reconnect(string id, Target dest) : id(std::move(id)), to(std::move(dest.value)) {}
    Reconnect(string id, SourceEnd source, Target dest) : Reconnect(std::move(id), std::move(source)) {
        to = std::move(dest.value);
    }
};
using Disconnect = Command<struct DisconnectTag, string>;
using DisconnectAll = Command<struct DisconnectAllTag, string>;
using GetConnectedPorts = Command<struct GetConnectedPortsTag, string>;
struct ListConnections final : ListNodes {
    explicit ListConnections(string parent) : ListNodes(std::move(parent)) { recursive = true; }
};
struct ExposeChildPort final : VulOperation {
    string parentId, id, alias;
    Endpoint endpoint;
    optional<string> queryType;
    vector<Field> fields;
    optional<vector<string>> dims;
    ExposeChildPort(string parent, string id, Endpoint endpoint, string alias, optional<string> queryType = {})
        : parentId(std::move(parent)), id(std::move(id)), alias(std::move(alias)),
          endpoint(std::move(endpoint)), queryType(std::move(queryType)) {}
};
using UnexposeChildPort = Command<struct UnexposeChildPortTag, string>;

struct CreateInstance final : VulOperation {
    string parentId, id, module, name;
    vector<Binding> bindings;
    optional<vector<string>> dims;
    CreateInstance(string parent, string id, string module, string name)
        : parentId(std::move(parent)), id(std::move(id)), module(std::move(module)), name(std::move(name)) {}
};
struct ReplaceInstance final : VulOperation {
    string id, module;
    ReplaceInstance(string id, string module) : id(std::move(id)), module(std::move(module)) {}
};
using GetBindings = Command<struct GetBindingsTag, string>;
inline Binding Param(string value) { return {{}, "param", std::move(value)}; }
inline Binding TypeArg(string value) { return {{}, "type", std::move(value)}; }
inline Binding OptionArg(string value) { return {{}, "option", std::move(value)}; }
inline Binding Coord(string value) { return {{}, "coord", std::move(value)}; }
struct SetBinding final : VulOperation {
    string id;
    Binding binding;
    SetBinding(string id, string name, Binding arg) : id(std::move(id)), binding(std::move(arg)) {
        binding.name = std::move(name);
    }
};
struct RemoveBinding final : VulOperation {
    string id, name;
    RemoveBinding(string id, string name) : id(std::move(id)), name(std::move(name)) {}
};
using ClearBindings = Command<struct ClearBindingsTag, string>;
struct SetInstanceShape final : SetDimensions { using SetDimensions::SetDimensions; };
struct SetClockConfig final : VulOperation {
    string id;
    optional<string> domain, div, phase;
    SetClockConfig(string id, optional<string> domain = {}, optional<string> div = {}, optional<string> phase = {})
        : id(std::move(id)), domain(std::move(domain)), div(std::move(div)), phase(std::move(phase)) {}
};
struct ListVersions final : ListNodes { explicit ListVersions(string id) : ListNodes(std::move(id)) {} };
struct SelectVersion final : VulOperation {
    string unitId, name;
    SelectVersion(string id, string name) : unitId(std::move(id)), name(std::move(name)) {}
};
struct DuplicateVersion final : VulOperation {
    string id, name, newId;
    DuplicateVersion(string id, string name, string newId = {})
        : id(std::move(id)), name(std::move(name)), newId(std::move(newId)) {}
};
using GetInterface = Command<struct GetInterfaceTag, string>;
} // namespace vulir
