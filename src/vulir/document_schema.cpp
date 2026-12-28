#include "document_schema.hpp"
#include <algorithm>

namespace vulir {
namespace {
vector<string> options(const string &kind, const string &key) {
    if (key == "mode" && kind == "connect") return {"cr_cs","cr_s","cr_r","s_cs"};
    if (key == "mode" && kind == "bram") return {"generic","1rw"};
    if (key == "mode" && kind == "id_pool") return {"alloc_first","free_first"};
    if (key == "mode" || key == "head_mode" || key == "tail_mode") return {"read_first","write_first"};
    if (key == "order") return {"min_first","max_first"};
    if (key == "end_priority") return {"head_first","tail_first"};
    if (key == "policy" && kind == "id_pool") return {"lowest","round_robin"};
    if (key == "policy") return {"fifo","lru","mru"};
    return {};
}

KindSpec describe(string k, unsigned scopes, const Kind *shape = nullptr) {
    KindSpec spec{k,!shape,scopes};
    auto field = [&](string key, string type, string syntax = {}) -> FieldSpec & {
        return spec.fields.emplace_back(FieldSpec{key,type,"/" + key,true,false,syntax});
    };
    auto children = [&](ChildList list, string key) {
        spec.children.push_back(list);
        field(key,"ID[]").writable = false;
    };
    for (auto key : {"id","kind"}) {
        auto &f = field(key,"string");
        f.formatRequired = true;
        f.writable = false;
    }
    if (!shape) {
        if (k=="module" || k=="component_interface") field("name","string").formatRequired = true;
        if (k=="header") field("dependencies","string[]").path = "/requires";
        if (k=="harness") {
            field("actuals","Binding[]");
            field("includes","string[]");
        }
        children(ChildList::Decls,"decls");
        return spec;
    }
    auto attrs = [&](const vector<string> &keys, bool required) {
        for (const auto &key : keys) {
            auto &f = field("attrs."+key,key=="init" ? "AssetSlot" : "string");
            f.path = "/" + key;
            f.aliases = {key};
            if (key == "alias") f.aliases.push_back("name");
            f.values = options(k,key);
            f.formatRequired = required;
            if (key=="init") f.syntax = "requires asset import";
            if (key=="ready") f.syntax = "requires implementation and handshake != false";
            if (key=="latency") f.syntax = "required except request-only pipeline";
            if (key=="ports" && k=="ireg") f.syntax = "forbidden in staged pipeline";
        }
    };
    attrs(shape->required,true);
    attrs(shape->optional,false);
    const bool port = k=="request" || k=="service";
    const bool use = k=="use_child_service" || k=="use_child_query";
    if (port || use || k=="alias" || k=="register" || k=="instance") field("dims","string[]","one expression per axis");
    if (port) field("handshake","bool");
    if (k=="query") field("debug","bool");
    if (port || k=="use_child_service") field("fields","Field[]","unique names");
    if (k=="instance" || k=="module_alias") field("bindings","Binding[]","unique names");
    if (k=="struct") field("members","Member[]","unique names");
    if (k=="enum") field("enum_items","EnumItem[]","nonempty").path = "/items";
    if (k=="option_parameter") field("items","string[]","nonempty, includes default");
    if (k=="set" || k=="map" || k=="sync_set" || k=="sync_map" ||
        k=="priority_queue" || k=="priority_map") field("hash","KeyHash","single line");
    if (use) field("child","Child","required");
    if (k=="connect") for (auto key : {"from","to"}) field(key,"Endpoint","required, matches mode");
    if (k=="connect_async") for (auto key : {"left","right"}) field(key,"AsyncRef","required port or queue end");
    if (k=="service" || k=="query") field("body","Code",k=="service" ?
        "required in implementation and harness, forbidden in interface" :
        "required in implementation, forbidden in interface and harness");
    if (k=="tick" || k=="global" || k=="simulation" || k=="helper" || k=="pipeline" ||
        k=="stage" || k=="query_impl" || k=="service_impl") field("body","Code","required");
    if (k=="register" || k=="ireg" || k=="state") field("reset","Code");
    if (k=="wire") field("init","Code");
    if (group(k)) children(ChildList::Decls,"decls");
    if (k=="stage") children(ChildList::States,"states");
    if (k=="pipeline" || k=="staged_pipeline") children(ChildList::Endpoints,"endpoints");
    return spec;
}
} // namespace

const vector<KindSpec> &describeKinds() {
    static const auto kinds = [] {
        vector<KindSpec> result{describe("header",scope::Header),describe("module",scope::Flat|scope::Wrapper),
            describe("harness",scope::Harness),describe("component_interface",scope::Public)};
        for (const auto &shape : nodeKinds()) result.push_back(describe(string(shape.name),shape.scopes,&shape));
        return result;
    }();
    return kinds;
}

const KindSpec &describeKind(const string &kind) {
    static const auto table = [] {
        std::map<string,const KindSpec *> map;
        for (const auto &k : describeKinds()) map.emplace(k.name,&k);
        return map;
    }();
    return *table.at(kind);
}

const FieldSpec *KindSpec::canonicalField(const string &key) const {
    auto it = std::ranges::find(fields,key,&FieldSpec::key);
    return it==fields.end() ? nullptr : &*it;
}

const FieldSpec *KindSpec::field(const string &key) const {
    if (auto match=canonicalField(key)) return match;
    for (const auto &f : fields)
        if (std::ranges::find(f.aliases,key)!=f.aliases.end()) return &f;
    return nullptr;
}
} // namespace vulir
