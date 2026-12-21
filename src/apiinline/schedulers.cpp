#include "apiinline/apiinline.hpp"

namespace apiinline {

static string portTemplate(unsigned count) {
    return "template<uint32_t P = 0> requires (P < " + std::to_string(count) + ")\n";
}

string priorityQueueHelpers(const VulStaticPriorityQueue &q, const VulStaticBundleLib &lib, const string &fn) {
    const string p = q.name + "__pq_";
    const string key = "const " + q.key.toString() + " key";
    const string size = p + "count[0].template to<uint32_t>()";
    const string read = portTemplate(q.read_ports);
    const string write = portTemplate(q.write_ports);
    string code = keyHashHelper(q, fn) + "uint32_t " + fn + "size() { return " + size + "; }\n"
        "bool " + fn + "empty() { return " + size + " == 0; }\n"
        "bool " + fn + "full() { return " + size + " == " + std::to_string(q.depth) + "; }\n"
        "void " + fn + "clrnext() { " + p + "clear_all[0] = true; }\n";
    code += read + "void " + fn + "peeknext() { " + p + "ren[P] = true; }\n";
    code += read + "void " + fn + "popnext() { " + p + "ren[P] = true; " + p + "pop[P] = true; }\n";
    code += read + "bool " + fn + "valid() { return " + p + "rvalid[P]; }\n";
    auto result = [&](const string &name, const VulStaticTypeSignature &type,
                      const vector<FlatField> &fields, const string &port) {
        code += read + type.toString() + " " + fn + name + "() {\n  " + type.toString() + " " + name +
            " = " + defaultValueExprForType(type, lib) + ";\n";
        for (const auto &field : fields) {
            const auto bits = packedSlice(p + port + "[P]", field);
            code += "  " + field.name + " = " + unpackFlatFieldValueExpr(field.name, bits, field) + ";\n";
        }
        code += "  return " + name + ";\n}\n";
    };
    result("key", q.key, q.key_fields, "rkey");
    if (q.has_value) result("value", q.value, q.value_fields, "rdata");
    code += write + "void " + fn + "pushnext(" + key +
        (q.has_value ? ", " + q.value.toString() + " value" : "") + ") {\n";
    if (q.storeKey()) code += packPort(p + "wkey", q.key_width, q.key_fields);
    if (q.has_value) code += packPort(p + "wdata", q.value_width, q.value_fields);
    code += "  " + p + "wprio[P] = Int<" + std::to_string(q.priority_bits) + ">(" + fn + "hash(key));\n"
        "  " + p + "wen[P] = true;\n}\n";
    code += write + "bool " + fn + "accepted() { return " + p + "accepted[P]; }\n";
    return code;
}

string idPoolHelpers(const VulStaticIDPool &pool, const string &fn) {
    const string p = pool.name + "__pool_";
    const string alloc = portTemplate(pool.alloc_ports);
    const string release = portTemplate(pool.free_ports);
    string code = "uint32_t " + fn + "available() { return " + p + "count[0].template to<uint32_t>(); }\n"
        "void " + fn + "clrnext() { " + p + "clear_all[0] = true; }\n";
    code += alloc + "void " + fn + "allocnext() { " + p + "request[P] = true; }\n";
    code += alloc + "bool " + fn + "allocated() { return " + p + "granted[P]; }\n";
    code += alloc + "uint32_t " + fn + "id() { return " + p + "result[P].template to<uint32_t>(); }\n";
    code += release + "void " + fn + "freenext(uint32_t id) { " + p + "release_id[P] = Int<32>(id); " +
        p + "release_en[P] = true; }\n";
    code += release + "bool " + fn + "freed() { return " + p + "freed[P]; }\n";
    return code;
}

} // namespace apiinline
