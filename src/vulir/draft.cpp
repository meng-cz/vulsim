#include "draft.hpp"
#include "document_json.hpp"
#include <limits>
#include <set>

namespace vulir {
namespace {
using Json = nlohmann::json;
string token(const string &key) {
    string result;
    for (char c : key) {
        if (c=='~') result+="~0";
        else if (c=='/') result+="~1";
        else result+=c;
    }
    return "/"+result;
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
    if constexpr (std::is_same_v<T,string>) {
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
        Json j{{"format","VULIR-Draft"},{"version",1},{"document",doc}};
        omitAbsent(j);
        return {{},j.dump()};
    } catch (const std::exception &e) { return {failure(ErrorCode::IR_JSON,e.what(),"/document")}; }
}

DraftResult<Document> decodeDraft(std::string_view bytes) {
    Document doc;
    try {
        // The JSON lexer treats a raw NUL as EOF even inside an iterator range.
        if (bytes.find('\0')!=std::string_view::npos) reject({},"Unexpected NUL in draft");
        // The DOM parser normally keeps only the last value of a duplicate.
        struct Frame { string path, key; size_t index=0; std::set<string> keys; bool array; };
        vector<Frame> stack;
        auto callback = [&](int, Json::parse_event_t event, Json &value) {
            using Event = Json::parse_event_t;
            if (event==Event::key) {
                auto &parent=stack.back();
                parent.key=token(value.get<string>());
                if (!parent.keys.insert(parent.key).second) reject(parent.path+parent.key,"Duplicate key");
            } else if (event==Event::object_end || event==Event::array_end) stack.pop_back();
            else {
                string path;
                if (!stack.empty()) {
                    auto &parent=stack.back();
                    path=parent.path+(parent.array ? "/"+std::to_string(parent.index++) : parent.key);
                }
                if (event==Event::array_start || event==Event::object_start)
                    stack.push_back({path,{},0,{},event==Event::array_start});
            }
            return true;
        };
        auto j=Json::parse(bytes.begin(),bytes.end(),callback);
        if (!j.is_object() || !j.contains("format") || j.at("format")!="VULIR-Draft") reject("/format","Expected VULIR-Draft");
        if (!j.contains("version") || !j.at("version").is_number_integer() || j.at("version")!=1)
            reject("/version","Unsupported draft version");
        for (const auto &[key,_] : j.items())
            if (key!="format" && key!="version" && key!="document") reject(token(key),"Unknown draft member");
        if (!j.contains("document")) reject("/document","Missing document");
        read(j.at("document"),doc,"/document");
        auto status=detail::checkDraftFormat(doc);
        if (!status.ok()) return {std::move(status)};
        return {{},std::move(doc)};
    } catch (const std::exception &e) { return {diagnose({},e,ErrorCode::IR_JSON)}; }
}
} // namespace vulir
