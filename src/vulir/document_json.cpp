#include "document_records.hpp"
#include <set>

namespace vulir {
namespace {
using Json = nlohmann::json;

[[noreturn]] void reject(const string &path, string reason) {
    raiseDiagnostic(failure(ErrorCode::IR_JSON, std::move(reason), path));
}

string token(const string &key) {
    return (Json::json_pointer{} / key).to_string();
}

// Only visit code-bearing members. In particular ROM attrs.init is an asset
// slot and a WHEN's attrs.expr is a declaration expression.
enum class Storage { Code, Text };

template<class Visit>
void visitDocumentCodes(Json &doc, const string &path, Visit visit) {
    auto children = [&](auto &&self, Json &parent, const char *list, const string &base) -> void {
        auto nodes = parent.find(list);
        if (nodes == parent.end() || !nodes->is_array()) return; // checked by the record reader
        for (size_t i = 0; i < nodes->size(); ++i) {
            auto &node = (*nodes)[i];
            const auto here = base + "/" + list + "/" + std::to_string(i);
            for (auto field : {"body", "reset", "init"}) {
                if (auto it = node.find(field); it != node.end())
                    visit(*it, here + "/" + field, Storage::Code);
            }
            if (auto it = node.find("attrs"); it != node.end() && it->contains("ready"))
                visit(it->at("ready"), here + "/attrs/ready", Storage::Text);
            if (auto it = node.find("hash"); it != node.end() && it->is_object()) {
                if (!it->contains("expr")) reject(here + "/hash/expr", "Missing member");
                visit(it->at("expr"), here + "/hash/expr", Storage::Text);
            }
            for (auto sub : {"decls", "endpoints", "states"}) self(self, node, sub, here);
        }
    };
    auto units = doc.find("units");
    if (units == doc.end() || !units->is_array()) return;
    for (size_t i = 0; i < units->size(); ++i)
        children(children, (*units)[i], "decls", path + "/units/" + std::to_string(i));
}
} // namespace

Json parseStrictJson(std::string_view bytes) {
    // The lexer accepts a raw NUL as EOF. The default DOM parser would also
    // overwrite a duplicate member before a record reader could detect it.
    struct Frame { string path, key; size_t index = 0; std::set<string> keys; bool array; };
    vector<Frame> stack;
    auto current = [&]() -> string {
        if (stack.empty()) return {};
        const auto &p = stack.back();
        return p.path + (p.array ? "/" + std::to_string(p.index) : p.key);
    };
    auto callback = [&](int, Json::parse_event_t event, Json &value) {
        using Event = Json::parse_event_t;
        if (event == Event::key) {
            auto &parent = stack.back();
            parent.key = token(value.get_ref<const string &>());
            if (!parent.keys.insert(parent.key).second) reject(current(), "Duplicate key");
        } else if (event == Event::object_end || event == Event::array_end) {
            stack.pop_back();
        } else {
            const bool start = event == Event::array_start || event == Event::object_start;
            auto path = start ? current() : string{};
            if (!stack.empty() && stack.back().array) ++stack.back().index;
            if (start) stack.push_back({std::move(path), {}, 0, {}, event == Event::array_start});
        }
        return true;
    };
    try {
        auto result = Json::parse(bytes.begin(), bytes.end(), callback);
        if (bytes.find('\0') != std::string_view::npos) reject({}, "Unexpected NUL in JSON");
        return result;
    } catch (const Json::exception &error) {
        // The parser can echo malformed UTF-8 from the input. Diagnostics
        // themselves must remain serializable, including in a JSON reply.
        reject(current(), validCodeText(error.what()) ? error.what() : "Invalid UTF-8 in JSON");
    }
}

Code readCodeJson(const Json &value, const string &path, bool allowPlain) {
    if (allowPlain && value.is_string()) {
        const auto &plain = value.get_ref<const string &>();
        if (!validCodeText(plain)) reject(path, "Expected UTF-8 code without NUL");
        return Code{plain};
    }
    if (!value.is_object()) reject(path, "Expected code object");
    for (auto key : {"lang", "text"}) {
        if (!value.contains(key)) reject(path + "/" + key, "Missing member");
        if (!value.at(key).is_string()) reject(path + "/" + key, "Expected string");
    }
    for (const auto &[key, _] : value.items())
        if (key != "lang" && key != "text") reject(path + token(key), "Unknown member");
    return parseCode(value.at("lang").get_ref<const string &>(),
                     value.at("text").get_ref<const string &>(), path);
}

Json writeCodeJson(std::string_view plain, CodePolicy policy, const string &path) {
    return formatCode(plain, policy, path);
}

void readDocumentCodes(Json &doc, int version, const string &path, bool snapshot) {
    visitDocumentCodes(doc, path, [&](Json &value, const string &where, Storage storage) {
        if (storage == Storage::Code && value.is_null() && snapshot) return;
        auto code = readCodeJson(value, where, storage == Storage::Text && version == 1);
        if (storage == Storage::Text) value = std::move(code.text);
        else value = code;
    });
}

void writeDocumentCodes(Json &doc, const string &path) {
    visitDocumentCodes(doc, path, [](Json &value, const string &where, Storage storage) {
        if (storage == Storage::Code && value.is_null()) return;
        if (storage == Storage::Code && value.at("lang") != Code{}.lang)
            reject(where + "/lang", "Expected normalized code");
        const auto &text = storage == Storage::Text ? value : value.at("text");
        value = writeCodeJson(text.get_ref<const string &>(), CodePolicy::Auto, where);
    });
}
} // namespace vulir
