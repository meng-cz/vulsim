// Emit the documentation schema from the same records as the lightweight reader.
// See regression/README.md#static-固定样本和-schema-再生成 for the regeneration command.
#include "vulir/static/records.hpp"
#include <json/json.hpp>
#include <cstdint>
#include <iostream>

namespace {
using Json = nlohmann::json;
using namespace vulir::statics::records;

Json fieldType(const string &type) {
    if (type.starts_with('['))
        return {{"type","array"},{"maxItems",UINT32_MAX},{"items",fieldType(type.substr(1,type.size()-2))}};
    if (type.starts_with("Map<")) {
        auto item = type.substr(4,type.size()-5);
        return {{"type","object"},{"propertyNames",fieldType(item == "F" ? "Str" : "Name")},
                {"additionalProperties",fieldType(item)}};
    }
    return {{"$ref","#/$defs/" + type}};
}

Json record(const Record &spec) {
    Json alternatives = Json::array();
    for (auto &[tag,fields] : spec.branches) {
        auto required = Json::array();
        auto properties = Json::object();
        if (!spec.selector.empty()) {
            required.push_back(spec.selector);
            properties[spec.selector] = {{"const",tag}};
        }
        for (auto &field : fields) {
            if (!field.optional) required.push_back(field.name);
            properties[field.name] = fieldType(field.type);
        }
        alternatives.push_back({{"type","object"},{"additionalProperties",false},
                                {"properties",properties},{"required",required}});
    }
    if (spec.selector.empty()) return alternatives.front();
    return {{"oneOf",alternatives}};
}

// JSON Schema cannot apply maximum to numbers stored as decimal strings.
// For the longest spelling, enumerate the first digit below the limit.
string positive(const string &limit) {
    auto n = limit.size();
    string out = "(?:[1-9][0-9]{0," + std::to_string(n-2) + "}";
    for (size_t i = 0; i < n; ++i) {
        char lo = i ? '0' : '1';
        char hi = limit[i]-1;
        if (hi < lo) continue;
        out += "|" + limit.substr(0,i);
        if (lo == hi) out += lo;
        else out += string("[") + lo + "-" + hi + "]";
        if (i+1 < n) out += "[0-9]{" + std::to_string(n-i-1) + "}";
    }
    return out + "|" + limit + ")";
}

Json spelling(const string &pattern) {
    // Also exclude a trailing newline with validators whose '$' permits it.
    return {{"type","string"},{"pattern","^" + pattern + R"((?![\s\S]))"}};
}

Json schema() {
    Json root = record(all().at("StaticProject"));
    root["$schema"] = "https://json-schema.org/draft/2020-12/schema";
    root["title"] = "VULIR-Static 1";
    root["description"] = "静态快照清单。使用 loadStatic 核对原始表示摘要、文件、代码、引用、布局及执行计划。";
    root["properties"]["top"]["const"] = "I0";
    for (auto key : {"instances","definitions","clocks","files"})
        root["properties"][key]["minItems"] = 1;
    auto &defs = root["$defs"];
    for (auto &[name,spec] : all())
        if (name != "StaticProject") defs[name] = record(spec);
    for (auto &[name,values] : choices) defs[name] = {{"type","string"},{"enum",values}};
    defs["Bool"] = {{"type","boolean"}};
    defs["Version"] = {{"type","integer"},{"const",1}};
    defs["U"] = {{"type","integer"},{"minimum",0},{"maximum",UINT32_MAX}};
    defs["P"] = {{"type","integer"},{"minimum",1},{"maximum",UINT32_MAX}};
    defs["S"] = {{"type","integer"},{"minimum",INT32_MIN},{"maximum",INT32_MAX}};
    defs["UInt64"] = spelling("(?:0|" + positive(std::to_string(UINT64_MAX)) + ")");
    defs["Int64"] = spelling("(?:0|" + positive(std::to_string(INT64_MAX)) +
                             "|-" + positive(std::to_string(INT64_MIN).substr(1)) + ")");
    defs["Str"] = spelling(R"([^\u0000]*)");
    defs["Name"] = spelling("[A-Za-z_][A-Za-z0-9_]*");
    defs["Digest"] = spelling("[0-9a-f]{64}");
    defs["Path"] = spelling(R"((?![A-Za-z]:)(?!\.{1,2}(?:/|$))[^\u0000/\\]+(?:/(?!\.{1,2}(?:/|$))[^\u0000/\\]+)*)");
    for (string id : {"I","D","T","C","F"})
        defs[id] = spelling(id + "(?:0|" + positive(std::to_string(UINT32_MAX)) + ")");
    defs["Unit"]["properties"]["owners"]["minItems"] = 1;
    auto &privateHeaders = defs["Inputs"]["properties"]["driverHeaders"];
    privateHeaders["minItems"] = 1;
    privateHeaders["uniqueItems"] = true;

    auto simulation = Json::parse(R"({
        "if":{"properties":{"target":{"properties":{"route":{"const":"sim"}}}}},
        "then":{"required":["driver"], "properties":{
            "target":{"required":["program"],"not":{"required":["rtlzzABI"]}},
            "inputs":{"not":{"required":["timing"]}}
        }},
        "else":{"properties":{
            "target":{"required":["rtlzzABI"],"not":{"required":["program"]}},
            "inputs":{"required":["timing"],"not":{"required":["trace"]}}
        }}
    })");
    auto driver = Json::parse(R"({
        "if":{"required":["driver"]},
        "then":{"properties":{"target":{"properties":{"rootPath":{"const":"sim/top"}}}}},
        "else":{"properties":{"inputs":{"not":{"required":["driverHeaders"]}},
                              "target":{"properties":{"journal":{"const":false}},
            "not":{"properties":{"rootPath":{"const":"sim/top"},"release":{"const":false}}}}}}
    })");
    root["allOf"] = Json::array({simulation,driver});
    defs["Code"]["if"] = {{"properties",{{"lang",{{"const","vulcppb64"}}}}}};
    defs["Code"]["then"]["properties"]["text"] =
        spelling("(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}[AEIMQUYcgkosw048]=|[A-Za-z0-9+/][AQgw]==)?");
    return root;
}
} // namespace

int main() {
    std::cout << schema().dump(2) << '\n';
}
