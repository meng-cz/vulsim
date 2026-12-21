#include "apiinline/apiinline.hpp"

namespace apiinline {

string keyHashHelper(const VulStaticKeyed &table, const string &fn) {
    return table.hash.toString() + " " + fn + "hash(const " + table.key.toString() +
        " key) { return (" + table.hash_expr + "); }\n";
}

string mapHelpers(const VulStaticMap &m, const VulStaticBundleLib &lib, const string &fn) {
    const string p = m.name + "__map_";
    const string key = "const " + m.key.toString() + " key";
    const string value = m.value.toString();
    auto address = [&](const string &side) {
        return packPort(p + side + "key", m.key_width, m.key_fields) +
            "  " + p + side + "hash[P] = Int<" + std::to_string(m.hash_width) + ">(" + fn + "hash(key));\n";
    };
    string code = keyHashHelper(m, fn);
    const string read = "template<uint32_t P = 0> requires (P < " + std::to_string(m.read_ports) + ")\n";
    const string write = "template<uint32_t P = 0> requires (P < " + std::to_string(m.write_ports) + ")\n";
    code += read + (m.sync ? "void " + fn + "readnext" : "bool " + fn + "read") +
        "(" + key + ") {\n" + address("r") + "  " + p + "ren[P] = true;\n";
    if (!m.sync) code += "  return " + p + "hit[P];\n";
    code += "}\n";
    if (m.sync) code += read + "bool " + fn + "hit() { return " + p + "hit[P]; }\n";
    if (m.has_value) {
        code += read + value + " " + fn + "value() {\n  " + value + " value = " +
            defaultValueExprForType(m.value, lib) + ";\n";
        for (const auto &f : m.value_fields)
            code += "  " + f.name + " = " + unpackFlatFieldValueExpr(f.name, packedSlice(p + "rdata[P]", f), f) + ";\n";
        code += "  return value;\n}\n";
    }
    code += write + "void " + fn + "writenext(" + key + (m.has_value ? ", " + value + " value" : "") +
        ") {\n" + address("w");
    if (m.has_value) code += packPort(p + "wdata", m.value_width, m.value_fields);
    code += "  " + p + "wen[P] = true;\n}\n";
    code += write + "void " + fn + "erasenext(" + key + ") {\n" + address("w") + "  " + p + "erase[P] = true;\n}\n";
    code += write + "void " + fn + "clrnext() { " + p + "clear_all[P] = true; }\n";
    return code;
}

} // namespace apiinline
