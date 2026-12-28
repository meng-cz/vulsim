#include "draft.hpp"
#include "document_records.hpp"
#include <limits>
#include <set>

namespace vulir {
namespace {
using Json = nlohmann::json;
string token(const string &key) {
    return (Json::json_pointer{} / key).to_string();
}
[[noreturn]] void reject(const string &path, string reason) {
    raiseDiagnostic(failure(ErrorCode::IR_JSON,std::move(reason),path));
}
void omitAbsent(Json &value) {
    if (value.is_object()) {
        for (auto it=value.begin(); it!=value.end();) {
            if (it->is_null()) it=value.erase(it);
            else { omitAbsent(*it); ++it; }
        }
    } else if (value.is_array()) for (auto &v : value) omitAbsent(v);
}

template<class T> void read(const Json &j,T &value,const string &path) {
    if constexpr (std::is_same_v<T,Code>) {
        // readDocumentCodes has already validated the object and both fields.
        j.get_to(value);
    } else if constexpr (std::is_same_v<T,string>) {
        if (!j.is_string()) reject(path,"Expected string");
        j.get_to(value);
    } else if constexpr (std::is_same_v<T,bool>) {
        if (!j.is_boolean()) reject(path,"Expected boolean");
        j.get_to(value);
    } else if constexpr (std::is_same_v<T,int32_t>) {
        if (!j.is_number_integer() || (j.is_number_unsigned() && j.get<uint64_t>()>INT32_MAX) ||
            j.get<int64_t>()<INT32_MIN || j.get<int64_t>()>INT32_MAX) reject(path,"Expected int32");
        j.get_to(value);
    } else if constexpr (requires { value.has_value(); }) {
        read(j,value.emplace(),path);
    } else if constexpr (requires { typename T::mapped_type; }) {
        if (!j.is_object()) reject(path,"Expected object");
        for (const auto &[key,child] : j.items()) read(child,value[key],path+token(key));
    } else if constexpr (requires { value.emplace_back(); }) {
        if (!j.is_array()) reject(path,"Expected array");
        for (size_t i=0;i<j.size();++i) read(j[i],value.emplace_back(),path+"/"+std::to_string(i));
    } else {
        if (!j.is_object()) reject(path,"Expected record");
        std::set<string> fields;
        visitMembers(value,[&](const string &key,auto &member) {
            fields.insert(key);
            if (auto it=j.find(key);it!=j.end()) read(*it,member,path+token(key));
            else if constexpr (!requires { member.has_value(); }) reject(path+token(key),"Missing member");
        });
        for (const auto &[key,_] : j.items()) if (!fields.contains(key)) reject(path+token(key),"Unknown member");
    }
}
} // namespace

DraftResult<string> encodeDraft(const Document &doc) {
    auto status = detail::checkDraftFormat(doc);
    if (!status.ok()) return {std::move(status)};
    try {
        Json j{{"format","VULIR-Draft"},{"version",2},{"document",doc}};
        omitAbsent(j);
        writeDocumentCodes(j.at("document"),"/document");
        return {{},j.dump()};
    } catch (const std::exception &e) {
        auto error = diagnose({},e,ErrorCode::IR_JSON);
        if (error.path.empty()) error.path = "/document";
        return {std::move(error)};
    }
}

DraftResult<Document> decodeDraft(std::string_view bytes) {
    Document doc;
    try {
        auto j=parseStrictJson(bytes);
        if (!j.is_object() || !j.contains("format") || j.at("format")!="VULIR-Draft") reject("/format","Expected VULIR-Draft");
        if (!j.contains("version") || !j.at("version").is_number_integer() || (j.at("version")!=1 && j.at("version")!=2))
            reject("/version","Unsupported draft version");
        for (const auto &[key,_] : j.items())
            if (key!="format" && key!="version" && key!="document") reject(token(key),"Unknown draft member");
        if (!j.contains("document")) reject("/document","Missing document");
        readDocumentCodes(j.at("document"),j.at("version").get<int>(),"/document");
        read(j.at("document"),doc,"/document");
        auto status=detail::checkDraftFormat(doc);
        if (!status.ok()) return {std::move(status)};
        return {{},std::move(doc)};
    } catch (const std::exception &e) { return {diagnose({},e,ErrorCode::IR_JSON)}; }
}
} // namespace vulir
