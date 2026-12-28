#include "definitions.hpp"

namespace vulir::statics::defs {
void assembleObjects(const Reader &reader, const Json &objects, Instance &m, const VulStaticBundleLib &bundles) {
    for (const auto &o : objects) {
        const string kind = o.at("kind"), name = o.at("name");
        auto sig = [&](const char *field) { return reader.sig(o.at(field)); };
        auto keyed = [&](VulStaticKeyed &k) {
            k.name = name;
            k.read_ports = o.at("readPorts");
            k.write_ports = o.at("writePorts");
            k.write_first = o.at("writeFirst");
            k.key = sig("key");
            k.has_value = o.contains("value");
            k.value = k.has_value ? sig("value") : VulStaticTypeSignature{"bool",0};
            k.custom_hash = o.contains("hash");
            k.hash = k.custom_hash ? reader.sig(o.at("hash").at("type")) : k.key;
            k.hash_expr = k.custom_hash ? str(o.at("hash").at("expr").at("text")) : "key";
            k.hash_width = reader.type(k.custom_hash ? o.at("hash").at("type") : o.at("key")).at("bits");
            flatten_type_signature(k.key,bundles,"key",k.key_width,k.key_fields);
            flatten_type_signature(k.value,bundles,"value",k.value_width,k.value_fields);
        };
        if (kind == "register") {
            auto &r = m.registers.emplace_back();
            r.name = name;
            r.signature = sig("type");
            r.dims = o.at("dims").get<Dims>();
            r.ports = o.at("ports");
            r.role = VulRegisterRole(std::ranges::find(roles,str(o.at("role"))) - roles);
            if (o.contains("reset")) r.reset_codelines = assembleBlock(o.at("reset"));
            r.trace_path = o.value("tracePath","");
        } else if (kind == "wire") {
            auto &wire = m.wires.emplace_back();
            wire.name = name;
            wire.signature = sig("type");
            if (o.contains("init")) wire.reset_codelines = assembleBlock(o.at("init"));
        } else if (kind == "bram") {
            bool shared = o.at("mode") == "1rw";
            m.brams.push_back({name,sig("type"),o.at("depth"),o.at("addressBits"),
                               shared ? 0 : o.at("readPorts").get<int64_t>(),
                               shared ? 0 : o.at("writePorts").get<int64_t>()});
        } else if (kind == "rom") {
            auto &r = m.roms.emplace_back();
            r.name = name;
            r.data_width = o.at("dataBits");
            r.addr_size = o.at("depth");
            r.addr_width = o.at("addressBits");
            r.read_ports = o.at("readPorts");
            r.slot = str(o.at("slot"));
        } else if (kind == "queue" || kind == "asyncQueue") {
            auto &q = kind == "queue" ? m.queues.emplace_back() : m.async_queues[name];
            q = {name,sig("element"),o.at("depth"),o.at("enqWidth"),o.at("deqWidth")};
        } else if (kind == "set" || kind == "map") {
            auto &k = m.maps.emplace_back();
            keyed(k);
            k.sync = o.at("sync");
            k.sets = o.at("sets");
            k.ways = o.at("ways");
            k.policy = VulStaticMap::Policy(std::ranges::find(policies,str(o.at("policy"))) - policies);
        } else if (kind == "priorityQueue" || kind == "priorityMap") {
            auto &q = m.priority_queues.emplace_back();
            keyed(q);
            q.depth = o.at("depth");
            q.priority_bits = o.at("priorityBits");
            q.min_first = o.at("minFirst");
        } else if (kind == "idPool") {
            m.id_pools.push_back({name,o.at("size"),o.at("allocPorts"),o.at("freePorts"),
                                  o.at("roundRobin"),o.at("freeFirst")});
        } else if (kind == "linkedList") {
            auto &l = m.linked_lists.emplace_back();
            l.name = name;
            l.type = sig("element");
            l.depth = o.at("depth");
            l.head_reads = o.at("headReads");
            l.tail_reads = o.at("tailReads");
            l.head_writes = o.at("headWrites");
            l.tail_writes = o.at("tailWrites");
            l.head_write_first = o.at("headWriteFirst");
            l.tail_write_first = o.at("tailWriteFirst");
            l.tail_first = o.at("tailFirst");
            flatten_type_signature(l.type,bundles,"value",l.width,l.fields);
        }
    }
}
} // namespace vulir::statics::defs
