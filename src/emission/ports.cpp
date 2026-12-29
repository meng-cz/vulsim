#include "emission/ports.hpp"
#include "module/transactions.hpp"

string portBulkBody(const VulStaticReqServ &port, const string &callee, bool lambda,
                    const string &first_argument) {
    string out;
    if (port.has_handshake) out += portArrayType("bool", port.port_dims) + " __vul_accepted{};\n";
    for (uint32_t i = 0; i < port.array_size; ++i) {
        const auto sub = portSubscript(i, port.port_dims);
        if (port.has_handshake) out += "__vul_accepted" + sub + " = ";
        out += callee + (lambda ? ".template operator()" : "") + "<" + std::to_string(i) + ">(";
        string args = first_argument;
        for (auto ref : port.param_order) {
            if (!args.empty()) args += ", ";
            args += (ref.kind == VulReqServParamKind::Arg ? port.args.at(ref.index).name : port.rets.at(ref.index).name) + sub;
        }
        out += args + ");\n";
    }
    if (port.has_handshake) out += "return __vul_accepted;\n";
    return out;
}
string portRuntimeSubscript(const string &index, const vector<ConfigRealValue> &dims) {
    string out;
    size_t stride = 1;
    for (size_t d = dims.size(); d-- > 0;) {
        string sub = index;
        if (stride > 1) sub += " / " + std::to_string(stride);
        if (d > 0) sub += " % " + std::to_string(dims[d]);
        out = "[" + sub + "]" + out;
        stride *= dims[d];
    }
    return out;
}

static string runtimeBulkBody(const VulStaticReqServ &port, const string &callee) {
    const string sub = portRuntimeSubscript("__vul_i", port.port_dims);
    string out;
    if (port.has_handshake) out += portArrayType("bool", port.port_dims) + " __vul_accepted{};\n";
    out += "for (size_t __vul_i = 0; __vul_i < " + std::to_string(port.array_size) + "; ++__vul_i) {\n";
    if (port.has_handshake) out += "__vul_accepted" + sub + " = ";
    out += callee + "(__vul_i";
    for (const auto &ref : port.param_order) {
        const auto &param = ref.kind == VulReqServParamKind::Arg ? port.args.at(ref.index) : port.rets.at(ref.index);
        out += ", " + param.name + sub;
    }
    out += ");\n}\n";
    if (port.has_handshake) out += "return __vul_accepted;\n";
    return out;
}

string portRequestFacade(const VulStaticReqServ &port, bool runtime_index) {
    if (!port.is_arrayed) return "";
    string params, coords, checks;
    for (size_t d = 0; d < port.port_dims.size(); ++d) {
        const string coord = "__vul_coord_" + std::to_string(d);
        if (d) { params += ", "; coords += ", "; }
        params += "uint32_t " + coord; coords += coord;
        checks += "static_assert(" + coord + " < " + std::to_string(port.port_dims[d]) + ", \"Transaction coordinate out of range\");\n";
    }
    const string callee = portFlatName(port.name);
    const string index = portIndexExpression(coords, port.port_dims);
    const string args = port.signatureArgNameList();
    const string call = runtime_index ? "(" + index + (args.empty() ? "" : ", " + args) + ")"
                                      : "<" + index + ">(" + args + ")";
    return "template<" + params + ">\n" + port.returnType() + " " + port.name + "(" + port.signatureArgOnly() + ") {\n" + checks
        + (port.has_handshake ? "return " : "") + callee + call + ";\n}\n"
        + portArrayType(port.returnType(), port.port_dims) + " " + port.name + "(" + portBulkArguments(port) + ") {\n"
        + (runtime_index ? runtimeBulkBody(port, callee) : portBulkBody(port, callee)) + "}\n";
}
