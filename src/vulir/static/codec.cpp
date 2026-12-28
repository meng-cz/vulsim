#include "codec.hpp"
#include "records.hpp"
#include "vulir/validate.hpp"

#include <algorithm>
#include <charconv>
#include <string_view>
#include <type_traits>

namespace vulir::statics {
namespace {
using Json = nlohmann::json;
using std::string_view;
using enum ErrorCode;

[[noreturn]] void reject(const string &path, string reason, ErrorCode code = IR_JSON) {
    auto error = failure(code,std::move(reason),path);
    error.phase = Phase::Format;
    raiseDiagnostic(std::move(error));
}

string token(const string &key) { return (Json::json_pointer{} / key).to_string(); }
const string &text(const Json &v) { return v.get_ref<const string &>(); }

template<class Integer>
bool decimal(const string &s) {
    Integer n;
    auto end = s.data() + s.size();
    auto [p,ec] = std::from_chars(s.data(),end,n);
    return ec == std::errc{} && p == end && std::to_string(n) == s;
}

bool relativePath(string_view s) {
    if (s.find('\\') != s.npos || (s.size() > 1 && s[1] == ':' &&
        (('A' <= s[0] && s[0] <= 'Z') || ('a' <= s[0] && s[0] <= 'z')))) return false;
    while (true) {
        auto end = s.find('/');
        auto part = s.substr(0,end);
        if (part.empty() || part == "." || part == "..") return false;
        if (end == s.npos) return true;
        s.remove_prefix(end + 1);
    }
}

void checkBlock(const Json &block, const string &path) {
    const auto &bytes = text(block.at("code").at("text"));
    const auto &ends = block.at("ends");
    size_t prev = 0;
    for (size_t i = 0; i < ends.size(); ++i) {
        auto end = ends[i].get<size_t>();
        // The public decoder checked UTF-8. Only continuation bytes split a character.
        if (end < prev || end > bytes.size() || (end < bytes.size() && (bytes[end] & 0xc0) == 0x80))
            reject(path + "/ends/" + std::to_string(i),"Invalid code fragment byte boundary");
        prev = end;
    }
    if (prev != bytes.size())
        reject(path + "/ends" + (ends.empty() ? "" : "/" + std::to_string(ends.size()-1)),
               "Final fragment must end at the decoded code length");
}

void checkFiles(const Json &files) {
    // A prefix may be separated from its descendant in byte order, e.g. a, a.b, a/b.
    std::map<string_view,size_t> paths;
    for (size_t i = 0; i < files.size(); ++i) {
        const auto &name = text(files.at(i).at("path"));
        auto where = "/files/" + std::to_string(i) + "/path";
        if (i && name <= text(files.at(i-1).at("path")))
            reject(where,"Expected distinct file paths in increasing UTF-8 byte order");
        for (auto p = name.find('/'); p != string::npos; p = name.find('/',p+1)) {
            if (auto it = paths.find(string_view(name).substr(0,p)); it != paths.end()) {
                auto error = failure(IR_JSON,"File also used as a directory",where);
                error.related.push_back("/files/" + std::to_string(it->second) + "/path");
                error.phase = Phase::Format;
                raiseDiagnostic(std::move(error));
            }
        }
        paths.emplace(name,i);
    }
}

// Two traversals use the same field types. The const traversal checks the
// serialized shape, the mutable traversal runs after digest verification.
template<class Value>
struct Reader {
    static constexpr bool shape = std::is_const_v<Value>;
    const Json &root;

    template<char Kind>
    void reference(const Json &v, const string &path, const char *table) const {
        if (!v.is_string()) reject(path,"Expected a typed reference",IR_ID);
        if constexpr (shape) return;
        try {
            if (staticIndex<Kind>(v) >= root.at(table).size())
                reject(path,"Index outside " + string(table),IR_ID);
        } catch (const std::invalid_argument &) {
            reject(path,"Expected " + string(1,Kind) + " followed by a canonical index",IR_ID);
        }
    }

    void record(Value &v, const string &path, const records::Record &spec) const {
        if (shape && !v.is_object()) reject(path,"Expected object");
        const auto &key = spec.selector;
        auto branch = spec.branches.begin();
        size_t count = 0;
        if (!key.empty()) {
            auto tag = v.find(key);
            if (tag == v.end() || !tag->is_string()) reject(path + "/" + key,"Expected string discriminator");
            branch = spec.branches.find(text(*tag));
            if (branch == spec.branches.end()) reject(path + "/" + key,"Unknown record discriminator");
            ++count;
        }
        const auto &fields = branch->second;
        for (const auto &field : fields) {
            auto it = v.find(field.name);
            if (it == v.end()) {
                if (shape && !field.optional) reject(path + "/" + field.name,"Missing member");
                continue;
            }
            ++count;
            read(*it,path + "/" + field.name,field.type);
        }
        if (shape && count != v.size()) {
            for (const auto &[name,_] : v.items())
                if ((key.empty() || name != key) && std::ranges::find(fields,name,&records::Field::name) == fields.end())
                    reject(path + token(name),"Unknown member");
        }
    }

    void read(Value &v, const string &path, const string &type) const {
        if (type.starts_with('[')) {
            if (shape && (!v.is_array() || v.size() > UINT32_MAX)) reject(path,"Expected array with uint32 length");
            auto item = type.substr(1,type.size()-2);
            for (size_t i = 0; i < v.size(); ++i) read(v[i],path + "/" + std::to_string(i),item);
        } else if (type.starts_with("Map<")) {
            if (shape && !v.is_object()) reject(path,"Expected map");
            auto item = type.substr(4,type.size()-5);
            for (auto &[key,val] : v.items()) {
                auto where = path + token(key);
                if (shape && (item == "F" ? !validCodeText(key) : !validName(key)))
                    reject(where,"Invalid map key");
                read(val,where,item);
            }
        } else if (type == "Code") {
            if constexpr (shape) record(v,path,records::all().at(type));
            else {
                auto code = readCodeJson(v,path);
                v.at("lang") = std::move(code.lang);
                v.at("text") = std::move(code.text);
            }
        } else if (type == "I") reference<'I'>(v,path,"instances");
        else if (type == "D") reference<'D'>(v,path,"definitions");
        else if (type == "T") reference<'T'>(v,path,"types");
        else if (type == "C") reference<'C'>(v,path,"clocks");
        else if (type == "F") reference<'F'>(v,path,"files");
        else if (auto it = records::all().find(type); it != records::all().end()) {
            record(v,path,it->second);
            if (!shape && type == "Block") checkBlock(v,path);
        } else if constexpr (shape) scalar(v,path,type);
    }

    void scalar(const Json &v, const string &path, const string &type) const {
        if (type == "Language") {
            if (!v.is_string()) reject(path,"Expected code language string");
        } else if (type == "Bool") {
            if (!v.is_boolean()) reject(path,"Expected boolean");
        } else if (type == "Version") {
            if (!v.is_number_integer() || v != 1) reject(path,"Unsupported version or ABI",IR_VERSION);
        } else if (type == "U" || type == "P" || type == "S") {
            // Avoid nlohmann's narrowing conversion and mixed signed comparisons.
            int64_t min = type == "S" ? INT32_MIN : type == "P" ? 1 : 0;
            int64_t max = type == "S" ? INT32_MAX : int64_t(UINT32_MAX);
            if (!v.is_number_integer() || (v.is_number_unsigned()
                ? v.get<uint64_t>() > uint64_t(max) || (min > 0 && v.get<uint64_t>() == 0)
                : v.get<int64_t>() < min || v.get<int64_t>() > max))
                reject(path,"Expected integer in [" + std::to_string(min) + ", " + std::to_string(max) + "]");
        } else if (auto choice = records::choices.find(type); choice != records::choices.end()) {
            if (!v.is_string() || std::ranges::find(choice->second,text(v)) == choice->second.end())
                reject(path,"Unsupported " + type, type == "Format" || type == "Dialect" ? IR_VERSION : IR_JSON);
        } else {
            if (!v.is_string() || !validCodeText(text(v))) reject(path,"Expected UTF-8 string without NUL");
            const auto &s = text(v);
            if (type == "Str") return;
            if (type == "Name" && validName(s)) return;
            if (type == "Path" && relativePath(s)) return;
            if (type == "Int64" && decimal<int64_t>(s)) return;
            if (type == "UInt64" && decimal<uint64_t>(s)) return;
            if (type == "Digest" && s.size() == 64 && s.find_first_not_of("0123456789abcdef") == string::npos) return;
            reject(path,"Invalid " + type);
        }
    }
};

void checkTarget(const Json &doc) {
    const auto &target = doc.at("target");
    bool sim = target.at("route") == "sim", driver = doc.contains("driver");
    if (sim != target.contains("program")) reject("/target/program","Only sim requires a program path");
    if (sim == target.contains("rtlzzABI")) reject("/target/rtlzzABI","Only RTL requires RTLzz ABI",IR_VERSION);
    if (driver && target.at("rootPath") != "sim/top") reject("/target/rootPath","Driver requires sim/top");
    if (!driver && (sim || target.at("journal") || (!target.at("release") && target.at("rootPath") == "sim/top")))
        reject("/driver","Target requires a driver");
    if (sim == doc.at("inputs").contains("timing")) reject("/inputs/timing","Only RTL requires timing");
    if (!sim && doc.at("inputs").contains("trace")) reject("/inputs/trace","Tracing requires sim");
}
} // namespace

void checkStaticShape(const Json &doc) {
    Reader<const Json>{doc}.read(doc,{},"StaticProject");
    checkTarget(doc);
    checkFiles(doc.at("files"));
}

void normalizeStatic(Json &doc) {
    Reader<Json>{doc}.read(doc,{},"StaticProject");
    if (doc.at("top") != "I0") reject("/top","The hardware root must be I0",IR_ID);
}

StaticProject decodeProject(Json wire) {
    normalizeStatic(wire);
    return StaticProject(std::move(wire));
}
} // namespace vulir::statics
