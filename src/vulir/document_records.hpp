#pragma once
#include "document_json.hpp"
#include "diagnostic.hpp"

// Internal raw member mappings for draft and snapshot storage only.
// readDocumentCodes must normalize the input before record conversion.
// The replay copy already contains plain text, never decode it again.

// The bundled JSON header disables optional::from_json when implicit
// conversions are enabled. Decode null explicitly, including optional<bool>.
namespace nlohmann {
template<class T> struct adl_serializer<std::optional<T>> {
    static void from_json(const json &j, std::optional<T> &v) {
        if (j.is_null()) v.reset();
        else v.emplace(j.get<T>());
    }
    static void to_json(json &j, const std::optional<T> &v) {
        if (v) j = *v;
        else j = nullptr;
    }
};
}

namespace vulir {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_ONLY_SERIALIZE(Code, text, lang)
inline void from_json(const nlohmann::json &j, Code &code) {
    if (j.at("lang") != Code{}.lang)
        raiseDiagnostic(failure(ErrorCode::IR_JSON, "Expected normalized code", "/lang"));
    code = Code{j.at("text").get<string>()};
}

// Snapshot and draft codecs enumerate exactly the same document members.
#define VULIR_VISIT_MEMBER(key) visit(#key, record.key);
#define VULIR_RECORD(T, ...) \
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(T, __VA_ARGS__) \
    template<class Visitor> void visitMembers(T &record, Visitor visit) { \
        NLOHMANN_JSON_EXPAND(NLOHMANN_JSON_PASTE(VULIR_VISIT_MEMBER, __VA_ARGS__)) \
    }
VULIR_RECORD(Member, name, type, dims)
VULIR_RECORD(EnumItem, name, value)
VULIR_RECORD(Field, role, name, type)
VULIR_RECORD(Binding, name, form, value)
VULIR_RECORD(Child, name, indices)
VULIR_RECORD(Endpoint, port, child)
VULIR_RECORD(AsyncRef, port, child, queue, side)
VULIR_RECORD(KeyHash, type, expr)
VULIR_RECORD(Node, kind, id, attrs, handshake, debug, dims, fields, bindings, members,
                                  enum_items, items, hash, child, from, to, left, right, body, reset, init,
                                  decls, endpoints, states)
VULIR_RECORD(Unit, kind, id, name, decls, dependencies, actuals, includes)
VULIR_RECORD(Entry, top, harness)
VULIR_RECORD(Import, kind, slot)
VULIR_RECORD(Position, line, column)
VULIR_RECORD(Origin, kind, uri, start, end, object, field)
VULIR_RECORD(Document, units, entry, imports, origins, format, version, dialect)
#undef VULIR_RECORD
#undef VULIR_VISIT_MEMBER
} // namespace vulir
