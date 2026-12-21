#include "apiinline/apiinline.hpp"

namespace apiinline {

string linkedListHelpers(const VulStaticLinkedList &list, const VulStaticBundleLib &lib, const string &fn) {
    const string port = list.name + "__list_";
    const string type = list.type.toString();
    const string size = port + "count[0].template to<uint32_t>()";
    string code = "uint32_t " + fn + "size() { return " + size + "; }\n"
        "bool " + fn + "empty() { return " + size + " == 0; }\n"
        "bool " + fn + "full() { return " + size + " == " + std::to_string(list.depth) + "; }\n"
        "void " + fn + "clrnext() { " + port + "clear_all[0] = true; }\n";

    // The two ends share the physical port arrays, with head ports first.
    auto emitEnd = [&](const string &end, unsigned reads, unsigned writes, unsigned rbase, unsigned wbase) {
        const string r = "P + " + std::to_string(rbase);
        const string w = "P + " + std::to_string(wbase);
        const string read = "template<uint32_t P = 0> requires (P < " + std::to_string(reads) + ")\n";
        const string write = "template<uint32_t P = 0> requires (P < " + std::to_string(writes) + ")\n";
        if (reads) {
            code += read + "void " + fn + "peek_" + end + "_next() { " + port + "ren[" + r + "] = true; }\n";
            code += read + "void " + fn + "pop_" + end + "_next() { " + port + "ren[" + r +
                "] = true; " + port + "pop[" + r + "] = true; }\n";
            code += read + "bool " + fn + end + "_valid() { return " + port + "rvalid[" + r + "]; }\n";
            code += read + type + " " + fn + end + "_value() {\n  " + type + " value = " +
                defaultValueExprForType(list.type, lib) + ";\n";
            for (const auto &field : list.fields) {
                const auto bits = packedSlice(port + "rdata[" + r + "]", field);
                code += "  " + field.name + " = " + unpackFlatFieldValueExpr(field.name, bits, field) + ";\n";
            }
            code += "  return value;\n}\n";
        }
        if (writes) {
            code += write + "void " + fn + "push_" + end + "_next(" + type + " value) {\n" +
                packPort(port + "wdata", list.width, list.fields, w) +
                "  " + port + "wen[" + w + "] = true;\n}\n";
            code += write + "bool " + fn + end + "_accepted() { return " + port + "accepted[" + w + "]; }\n";
        }
    };
    emitEnd("head", list.head_reads, list.head_writes, 0, 0);
    emitEnd("tail", list.tail_reads, list.tail_writes, list.head_reads, list.head_writes);
    return code;
}

} // namespace apiinline
