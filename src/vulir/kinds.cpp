#include "kinds.hpp"
#include "diagnostic.hpp"
#include "errormsg.hpp"

namespace vulir {
namespace {
using namespace scope;
const Kind kinds[] = {
    {"config", "CONFIG", Header | Module, {"name", "value"}},
    {"derived", "DERIVED", Module | Public, {"name", "value"}},
    {"export_value", "EXPORT_VALUE", Signature, {"name", "value"}},
    {"export_type", "EXPORT_TYPE", Signature, {"name", "type"}},
    {"parameter", "PARAMETER", Signature, {"name", "default"}},
    {"bool_parameter", "BOOL_PARAMETER", Signature, {"name", "default"}},
    {"type_parameter", "TYPE_PARAMETER", Signature, {"name"}, {"default"}, {"name", "default"}},
    {"option_parameter", "OPTION_PARAMETER", Signature, {"name", "default"}},
    {"require", "REQUIRE", Module | Public, {"expr", "message"}},
    {"alias", "ALIAS", Header | Module, {"name", "type"}},
    {"struct", "STRUCT", Header | Module, {"name"}},
    {"enum", "ENUM", Header | Module, {"name"}},
    {"when", "WHEN", Module | Public | Pipeline, {"expr"}},
    {"interface", "INTERFACE", Wrapper, {}},
    {"use_version", "USE_VERSION", Wrapper, {"name"}},
    {"version", "VERSION", Wrapper, {"name"}},
    {"module_alias", "MODULE_ALIAS", Module, {"name", "module"}},
    {"instance", "CHILD_INSTANCE", Module, {"module", "name"}, {"clock_domain", "clock_div", "clock_phase"}},
    {"register", "REGISTER", Module, {"name", "type"}, {"ports"}},
    {"wire", "WIRE", Module, {"name", "type"}},
    {"bram", "BRAM", Module, {"name", "type", "size"}, {"read_ports", "write_ports", "mode"}},
    {"rom", "ROM", Module, {"name", "data_width", "size", "init"}, {"read_ports"}, {"name", "data_width", "size"}},
    {"queue", "QUEUE", Module, {"name", "type", "depth"}, {"enq_width", "deq_width"}},
    {"async_queue", "ASYNCQUEUE", Module, {"name", "type", "depth"}, {"enq_width", "deq_width", "enq", "deq"}},
    {"async_enq", "ASYNCENQ", Signature, {"name"}, {"type", "width"}},
    {"async_deq", "ASYNCDEQ", Signature, {"name"}, {"type", "width"}},
    {"connect_async", "CONNECT_ASYNCQUEUE", Module, {}},
    {"set", "SET", Module, {"name", "key"}, {"ways", "sets", "policy", "read_ports", "write_ports"}},
    {"map", "MAP", Module, {"name", "key", "value"}, {"ways", "sets", "policy", "read_ports", "write_ports"}},
    {"sync_set", "SYNCSET", Module, {"name", "key"}, {"ways", "sets", "policy", "read_ports", "write_ports", "mode"}},
    {"sync_map", "SYNCMAP", Module, {"name", "key", "value"}, {"ways", "sets", "policy", "read_ports", "write_ports", "mode"}},
    {"priority_queue", "PRIORITYQUEUE", Module, {"name", "key", "depth"}, {"read_ports", "write_ports", "priority_bits", "order", "mode"}},
    {"priority_map", "PRIORITYMAP", Module, {"name", "key", "value", "depth"}, {"read_ports", "write_ports", "priority_bits", "order", "mode"}},
    {"id_pool", "IDPOOL", Module, {"name", "size"}, {"alloc_ports", "free_ports", "policy", "mode"}},
    {"linked_list", "LINKEDLIST", Module, {"name", "type", "depth"}, {"read_ports", "write_ports", "head_read_ports",
        "head_write_ports", "tail_read_ports", "tail_write_ports", "mode", "head_mode", "tail_mode", "end_priority"}},
    {"request", "REQUEST", Port, {"name"}},
    {"service", "SERVICE", Port | Implementation, {"name"}, {"priority", "ready"}},
    {"service_impl", "SERVICE_IMPL", Module, {"name"}, {"ready"}},
    {"query", "QUERY", Port | Implementation, {"name", "type"}},
    {"query_impl", "QUERY_IMPL", Module, {"name"}},
    {"use_child_service", "USE_CHILD_SERVICE", Module, {"port", "alias"}, {}, {}},
    {"use_child_query", "USE_CHILD_QUERY", Module, {"port", "alias", "type"}, {}, {}},
    {"connect", "CONNECT", Module, {"mode"}, {}, {}},
    {"tick", "TICK_IMPL", Module, {}},
    {"helper", "HELPER", Header | Module, {}},
    {"global", "GLOBAL", Harness, {}},
    {"simulation", "SIMULATION", Harness, {}},
    {"pipeline", "PIPELINE", Module, {"name"}, {"latency", "decomp"}, {"name", "latency", "decomp"}},
    {"staged_pipeline", "STAGED_PIPELINE", Module, {"name"}},
    {"stage", "STAGE", Pipeline, {"name"}},
    {"pipevar", "PIPEVAR", Pipeline, {"name", "type"}},
    {"ireg", "IREG", FixedEndpoint | StagedEndpoint, {"name", "type"}, {"ports"}},
    {"oreg", "OREG", FixedEndpoint | StagedEndpoint, {"name", "type"}},
    {"ivalid", "IVALID", FixedEndpoint, {"name"}, {"ports"}},
    {"ovalid", "OVALID", FixedEndpoint | StagedEndpoint, {"name"}},
    {"request_at", "PIPELINE_REQUEST", FixedEndpoint, {"name", "stage"}},
    {"state", "STATE", Stage, {"name", "type"}},
};
}

vector<DeclaredName> declaredNames(const Node &node) {
    vector<DeclaredName> result;
    auto add = [&](const char *key, bool port) {
        auto it = node.attrs.find(key);
        if (it!=node.attrs.end()) result.push_back({it->second,port});
    };
    const auto &k = node.kind;
    if (k=="use_version" || k=="request_at") return result;
    add("name",k=="request" || k=="service" || k=="query" || k=="async_enq" || k=="async_deq");
    if (k=="use_child_service" || k=="use_child_query") add("alias",true);
    if (k=="async_queue") {
        add("enq",true);
        add("deq",true);
    }
    if (k=="option_parameter")
        for (const auto &literal : node.items) result.push_back({literal,false});
    return result;
}

std::span<const Kind> nodeKinds() { return kinds; }

const Kind &bySpelling(std::string_view spelling) {
    if (spelling == "CONNECT_CR_CS" || spelling == "CONNECT_CR_S" ||
        spelling == "CONNECT_CR_R" || spelling == "CONNECT_S_CS") return byName("connect");
    for (const auto &kind : kinds)
        if (kind.spelling == spelling && kind.name != "connect") return kind;
    throw VulException("No handler registered for macro: " + string(spelling));
}

const Kind *findKind(std::string_view name) {
    for (const auto &kind : kinds) if (kind.name == name) return &kind;
    return nullptr;
}

const Kind &byName(std::string_view name) {
    if (const auto *kind = findKind(name)) return *kind;
    raiseDiagnostic(failure(ErrorCode::IR_SCHEMA, "Unknown node kind " + string(name)));
}
} // namespace vulir
