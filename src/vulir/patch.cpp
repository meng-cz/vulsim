#include "editor_internal.hpp"
#include "code_codec.hpp"
#include "navigation.hpp"

namespace vulir {
namespace {
string attribute(string key) {
    if (key=="dims" || key=="handshake" || key=="debug" || key.starts_with("attrs.")) return key;
    return "attrs." + key;
}
}
SetAttribute::SetAttribute(string id, string key, FieldValue value)
    : PatchNode(std::move(id),{{attribute(std::move(key)),std::move(value)}}) {}
UnsetAttribute::UnsetAttribute(string id, string key)
    : PatchNode(std::move(id),{},{attribute(std::move(key))}) {}
SetCode::SetCode(string id, string field, string text, string lang)
    : PatchNode(std::move(id),{{std::move(field),Code{std::move(text),std::move(lang)}}}) {}

namespace editing {
namespace {
// Projection and exchange use exactly the same member names and types.
template<class T, class F> bool member(T &object, const string &key, F visit) {
    if constexpr (std::is_same_v<std::remove_const_t<T>,Unit>) {
        if (key=="name") visit(object.name);
        else if (key=="dependencies") visit(object.dependencies);
        else if (key=="actuals") visit(object.actuals);
        else if (key=="includes") visit(object.includes);
        else return false;
    } else {
        if (key=="handshake") visit(object.handshake);
        else if (key=="debug") visit(object.debug);
        else if (key=="dims") visit(object.dims);
        else if (key=="fields") visit(object.fields);
        else if (key=="bindings") visit(object.bindings);
        else if (key=="members") visit(object.members);
        else if (key=="enum_items") visit(object.enum_items);
        else if (key=="items") visit(object.items);
        else if (key=="hash") visit(object.hash);
        else if (key=="child") visit(object.child);
        else if (key=="from") visit(object.from);
        else if (key=="to") visit(object.to);
        else if (key=="left") visit(object.left);
        else if (key=="right") visit(object.right);
        else if (key=="body") visit(object.body);
        else if (key=="reset") visit(object.reset);
        else if (key=="init") visit(object.init);
        else return false;
    }
    return true;
}

template<class T> FieldMap project(const T &object, const vector<string> &fields) {
    FieldMap row;
    for (const auto &key : fields) {
        if (key=="id") row.emplace(key,object.id);
        else if (key=="kind") row.emplace(key,object.kind);
        else if (!member(object,key,[&](const auto &field) {
            if constexpr (requires { field.has_value(); }) {
                if (field) row.emplace(key,*field);
            } else row.emplace(key,field);
        })) {
            if constexpr (std::is_same_v<T,Node>) {
                auto attr = key.starts_with("attrs.") ? key.substr(6) : key;
                if (auto it = object.attrs.find(attr); it!=object.attrs.end()) row.emplace(key,it->second);
                else if (key=="name" && object.attrs.contains("alias")) row.emplace(key,object.attrs.at("alias"));
            }
        }
    }
    return row;
}
using Changes = std::map<string,optional<FieldValue>>;
template<class T> void exchange(T &object, Changes &changes) {
    for (auto &[key,value] : changes) {
        auto take = [&]<class V>(V &field) {
            if (value) {
                auto *supplied = std::get_if<V>(&*value);
                require(supplied,IR_SCHEMA,"Wrong field type for " + key,object.id,key);
                std::swap(field,*supplied);
            } else {
                value.emplace(std::move(field));
                field = {};
            }
        };
        if (member(object,key,[&](auto &field) {
            if constexpr (requires { field.has_value(); }) {
                if (!value) {
                    if (field) value.emplace(std::move(*field));
                    field.reset();
                } else if (field) take(*field);
                else {
                    take(field.emplace());
                    value.reset();
                }
            } else take(field);
        })) continue;
        if constexpr (std::is_same_v<T,Node>) {
            if (key.starts_with("attrs.") && key.size()>6) {
                const auto name = key.substr(6);
                auto it = object.attrs.find(name);
                if (it!=object.attrs.end()) {
                    if (value) take(it->second);
                    else {
                        value.emplace(std::move(it->second));
                        object.attrs.erase(it);
                    }
                } else if (value) {
                    take(object.attrs[name]);
                    value.reset();
                }
                continue;
            }
        }
        raiseDiagnostic(operationFailure(IR_SCHEMA,"Unknown or immutable field " + key,object.id,key));
    }
}
OperationResult patch(Editor &editor, const Design &d, const PatchNode &op, bool isUnit) {
    const auto targetField = op.set.size()+op.unset.size()==1
        ? (op.set.empty() ? op.unset.front() : op.set.begin()->first) : "id";
    auto site = object(d.document,op.id,nullptr,targetField);
    require(site.steps.empty()==isUnit,IR_SCOPE,"Unexpected patch target " + op.id,op.id,"id");
    const auto &kind = isUnit ? d.document.units[site.unit].kind : site.node(d.document).kind;
    const auto &spec = describeKind(kind);
    Changes changes;
    auto add = [&](const string &key,optional<FieldValue> value) {
        const auto *field = spec.canonicalField(key);
        require(field && field->writable,IR_SCHEMA,"Unknown or immutable field " + key,op.id,key);
        if (value && field->type == "Code") {
            auto *code = std::get_if<Code>(&*value);
            require(code,IR_SCHEMA,"Wrong field type for " + key,op.id,key);
            try {
                *code = parseCode(code->lang, code->text, field->path);
            } catch (const std::exception &error) {
                auto status = diagnose({}, error);
                status.path.insert(0, locate(d.document, op.id).path);
                status.target = op.id;
                status.field = key;
                raiseDiagnostic(std::move(status));
            }
        }
        require(changes.emplace(key,std::move(value)).second,IR_SCHEMA,"Conflicting edits to " + key,op.id,key);
    };
    for (const auto &[key,value] : op.set) add(key,value);
    for (const auto &key : op.unset) add(key,std::nullopt);
    require(!changes.empty(),IR_SCHEMA,"Empty patch",op.id,"set");
    editor.reversible([site,changes=std::move(changes),saved=SourceInfo{}](Design &live) mutable {
        auto &u = live.document.units.at(site.unit);
        auto pos = live.environment.sources.find(u.id);
        if (site.steps.empty()) {
            exchange(u,changes);
            if (pos!=live.environment.sources.end() && changes.contains("actuals"))
                pos->second.actuals.swap(saved.actuals);
        } else {
            auto &n = site.node(live.document);
            exchange(n,changes);
            if (pos!=live.environment.sources.end()) {
                exchangeKey(pos->second.declarations,saved.declarations,n.id);
                if (changes.contains("body") || changes.contains("reset") || changes.contains("init"))
                    exchangeKey(pos->second.code,saved.code,n.id);
            }
        }
    });
    return {};
}
template<class Op> OperationResult editField(Editor &e, const Design &d, const Op &op) {
    const auto &n = node(d,op.id);
    auto update = [&](auto records, string key) {
        using Record = typename decltype(records)::value_type;
        auto check = [&](size_t index, const string &field="index") {
            require(index<records.size(),IR_INDEX,"Field index out of range",op.id,field);
        };
        if constexpr (std::is_same_v<Op,MoveField>) {
            check(op.from,"from");
            check(op.to,"to");
            auto item = std::move(records[op.from]);
            records.erase(records.begin()+op.from);
            records.insert(records.begin()+op.to,std::move(item));
        } else if constexpr (std::is_same_v<Op,RemoveField>) {
            check(op.index);
            records.erase(records.begin()+op.index);
        } else {
            auto field = std::get_if<Record>(&op.field);
            require(field,IR_SCHEMA,"Expected " + key,op.id,"field");
            if constexpr (std::is_same_v<Op,InsertField>) {
                auto i = op.index==append ? records.size() : op.index;
                require(i<=records.size(),IR_INDEX,"Field insertion index out of range",op.id,"index");
                records.insert(records.begin()+i,*field);
            } else {
                check(op.index);
                records[op.index] = *field;
            }
        }
        return patch(e,d,PatchNode{op.id,{{key,std::move(records)}}},false);
    };
    if (n.kind=="struct") return update(n.members,"members");
    require(n.kind=="request" || n.kind=="service" || n.kind=="use_child_service", IR_SCOPE,"Expected a port or struct",op.id,"id");
    return update(n.fields,"fields");
}
} // namespace

FieldMap projectFields(const Node &n, const vector<string> &fields) { return project(n,fields); }
FieldMap projectFields(const Unit &u, const vector<string> &fields) { return project(u,fields); }
OperationResult run(Editor &e, const Design &d, const PatchNode &op) { return patch(e,d,op,false); }
OperationResult run(Editor &e, const Design &d, const PatchUnit &op) { return patch(e,d,op,true); }
OperationResult run(Editor &e, const Design &d, const InsertField &op) { return editField(e,d,op); }
OperationResult run(Editor &e, const Design &d, const UpdateField &op) { return editField(e,d,op); }
OperationResult run(Editor &e, const Design &d, const RemoveField &op) { return editField(e,d,op); }
OperationResult run(Editor &e, const Design &d, const MoveField &op) { return editField(e,d,op); }
void registerPatches() {
    install<PatchNode,PatchUnit,SetAttribute,UnsetAttribute,SetCode,SetDimensions,InsertField,UpdateField,RemoveField,MoveField>();
}
} // namespace editing
} // namespace vulir
