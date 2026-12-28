#include "capture_definitions.hpp"

namespace vulir::statics::defs {
Json captureObjects(Writer &w, const Instance &m) {
    Json objects = Json::array();
    for (const auto &r : m.registers) {
        Json obj = {{"kind","register"},{"name",r.name},{"type",w.ref(r.signature)},{"dims",r.dims},
                    {"ports",r.ports},{"role",roles[int(r.role)]}};
        if (!r.reset_codelines.empty()) obj["reset"] = captureBlock(r.reset_codelines);
        if (!r.trace_path.empty()) obj["tracePath"] = r.trace_path;
        objects.push_back(std::move(obj));
    }
    for (const auto &wire : m.wires) {
        Json obj = {{"kind","wire"},{"name",wire.name},{"type",w.ref(wire.signature)}};
        if (!wire.reset_codelines.empty()) obj["init"] = captureBlock(wire.reset_codelines);
        objects.push_back(std::move(obj));
    }
    for (const auto &b : m.brams) {
        bool shared = !b.read_ports && !b.write_ports;
        objects.push_back({{"kind","bram"},{"name",b.name},{"type",w.ref(b.data_type)},
                           {"depth",b.addr_size},{"addressBits",b.addr_width},{"mode",shared ? "1rw" : "generic"},
                           {"readPorts",shared ? 1 : b.read_ports},{"writePorts",shared ? 1 : b.write_ports}});
    }
    for (const auto &r : m.roms)
        objects.push_back({{"kind","rom"},{"name",r.name},{"dataBits",r.data_width},{"depth",r.addr_size},
                           {"addressBits",r.addr_width},{"readPorts",r.read_ports},{"slot",r.slot}});
    auto queue = [&](const VulStaticQueue &q, const string &kind) {
        objects.push_back({{"kind",kind},{"name",q.name},{"element",w.ref(q.type)},{"depth",q.depth},
                           {"enqWidth",q.enq_width},{"deqWidth",q.deq_width}});
    };
    for (const auto &q : m.queues) queue(q,"queue");
    for (const auto &[name,q] : m.async_queues) queue(q,"asyncQueue");
    auto keyed = [&](const VulStaticKeyed &k, const string &kind, Json obj) {
        obj["kind"] = kind;
        obj["name"] = k.name;
        obj["key"] = w.ref(k.key);
        if (k.has_value) obj["value"] = w.ref(k.value);
        if (k.custom_hash) obj["hash"] = {{"type",w.ref(k.hash)},{"expr",writeCodeJson(k.hash_expr)}};
        obj["readPorts"] = k.read_ports;
        obj["writePorts"] = k.write_ports;
        obj["writeFirst"] = k.write_first;
        objects.push_back(std::move(obj));
    };
    for (const auto &k : m.maps)
        keyed(k,k.has_value ? "map" : "set",
              {{"sync",k.sync},{"sets",k.sets},{"ways",k.ways},{"policy",policies[k.policy]}});
    for (const auto &q : m.priority_queues)
        keyed(q,q.has_value ? "priorityMap" : "priorityQueue",
              {{"depth",q.depth},{"priorityBits",q.priority_bits},{"minFirst",q.min_first}});
    for (const auto &p : m.id_pools)
        objects.push_back({{"kind","idPool"},{"name",p.name},{"size",p.size},{"allocPorts",p.alloc_ports},
                           {"freePorts",p.free_ports},{"roundRobin",p.round_robin},{"freeFirst",p.free_first}});
    for (const auto &l : m.linked_lists)
        objects.push_back({{"kind","linkedList"},{"name",l.name},{"element",w.ref(l.type)},{"depth",l.depth},
                           {"headReads",l.head_reads},{"tailReads",l.tail_reads},{"headWrites",l.head_writes},
                           {"tailWrites",l.tail_writes},{"headWriteFirst",l.head_write_first},
                           {"tailWriteFirst",l.tail_write_first},{"tailFirst",l.tail_first}});
    return objects;
}
} // namespace vulir::statics::defs
