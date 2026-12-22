#include "session.hpp"
#include "component/package.hpp"
#include "component/generator_detail.hpp"
#include "rtl_ports.hpp"

#include <libxml/parser.h>
#include <fstream>
#include <limits>
#include <set>


namespace vulcomponent {

Json svPins(const Json &spec) {
    using namespace rtlgen::detail;
    Json pins = Json::array();
    std::set<string> seen;
    auto add = [&](const string &name, uint32_t width, bool input, uint32_t count = 0) {
        if (!seen.insert(name).second) throw VulException("E_INTERFACE: duplicate ABI pin " + name);
        pins.push_back({{"name",name}, {"input",input}, {"width",width}, {"count",count}});
    };
    add("clk", 1, true);
    add("rstn", 1, true);
    for (bool service : {false,true}) {
        for (const auto &transaction : spec.at(service ? "services" : "requests")) {
            const auto name = transaction.at("name").get<string>();
            const auto &shape = transaction.at("dimensions");
            uint32_t count = shape.empty() ? 0 : 1;
            for (auto &d : shape) {
                const auto dim = d.get<uint64_t>();
                if (!dim || dim > UINT32_MAX / count)
                    throw VulException("E_INTERFACE: invalid dimensions of " + name);
                count *= dim;
            }
            add(reqservVldPort(name), 1, service, count);
            if (transaction.at("handshake").get<bool>()) add(reqservRdyPort(name), 1, !service, count);
            for (const auto &arg : transaction.at("arguments"))
                add(reqservArgPort(name, arg.at("name").get<string>()), arg.at("width").get<uint32_t>(),
                    service == (arg.at("direction") == "ARG"), count);
        }
    }
    for (const auto &query : spec.at("queries"))
        add(queryPort(query.at("name").get<string>()), query.at("width").get<uint32_t>(), false);
    for (const auto &port : spec.at("async_ports")) {
        auto name = port.at("name").get<string>();
        if (!port.contains("element_width") || !port.at("width").get<uint32_t>())
            throw VulException("E_BIND: unresolved ASYNC pin " + name);
        for (const auto &pin : asyncPins(port.at("direction") == "enq", port.at("width").get<uint32_t>(),
                                         port.at("element_width").get<uint32_t>()))
            add(asyncPortBase(name) + pin.name, pin.width, pin.input);
    }
    return pins;
}

// Resolve shape mappings once per specialization. Use the frozen ABI, not a
// second evaluator of VUL type names, expressions or conditional declarations.
void bindSVShapes(Definition &def, const Implementation &impl, const Json &request) {
    const auto &meta = impl.metadata->value;
    if (!meta.contains("port_shapes")) return;
    const auto pins = svPins(request.at("spec"));
    std::map<string,const Json *> active;
    for (const auto &pin : pins) active.emplace(pin.at("name").get<string>(),&pin);
    std::set<string> resolved;
    for (const auto &[name,shape] : meta.at("port_shapes").items()) {
        const string logical = shape.value("pin",name);
        const bool input = shape.at("input"), array = shape.value("array",false);
        const auto it = active.find(logical);
        const bool enabled = it != active.end() && it->second->at("input") == input &&
                             (it->second->at("count") != 0) == array;
        if (enabled) {
            if (!def.pins.emplace(logical,name).second)
                throw VulException("E_INTERFACE: duplicate binding for " + logical);
            resolved.insert(logical);
        } else {
            if (!shape.contains("enabled"))
                throw VulException("E_INTERFACE: missing or incompatible pin " + logical);
            def.inactive_pins[name] = {input,array};
        }
        auto bind = [&](const string &key, uint32_t value) {
            const auto attr = shape.find(key);
            if (attr == shape.end()) return;
            auto parameter = attr->get<string>();
            if (!def.rtl_parameters.emplace(parameter,value).second)
                throw VulException("E_INTERFACE: duplicate SV parameter mapping " + parameter);
        };
        bind("enabled",enabled);
        bind("width",enabled ? it->second->at("width").get<uint32_t>() : 1);
        if (array) bind("count",enabled ? it->second->at("count").get<uint32_t>() : 1);
    }
    for (const auto &[name,shape] : meta.at("port_shapes").items()) {
        const string logical = shape.value("pin",name);
        if (active.contains(logical) && !resolved.contains(logical))
            throw VulException("E_INTERFACE: no compatible port_shapes mapping for " + logical);
    }
}

namespace {
bool tie(const string &value) {
    return value == "1'b0" || value == "1'b1";
}

string mapped(const Definition &def, const string &pin) {
    const auto found = def.pins.find(pin);
    if (found == def.pins.end()) return pin;
    if (tie(found->second)) throw VulException("E_INTERFACE: constant overrides public pin " + pin);
    return found->second;
}
} // namespace

vector<string> svInstance(const Definition &def, const string &instance, vector<string> bindings) {
    // Rename all pins simultaneously, including permutations such as a <-> b.
    std::set<string> used, actual;
    for (auto &binding : bindings) {
        const auto formal = binding.substr(1, binding.find('(') - 1);
        const auto name = mapped(def, formal);
        used.insert(formal);
        if (!actual.insert(name).second)
            throw VulException("E_INTERFACE: duplicate SV binding of " + name);
        binding.replace(1, formal.size(), name);
    }
    for (const auto &[pin, value] : def.pins) {
        if (tie(value)) {
            if (!actual.insert(pin).second)
                throw VulException("E_INTERFACE: duplicate tie on mapped SV pin " + pin);
            bindings.push_back("." + pin + "(" + value + ")");
        } else if (!used.contains(pin)) {
            throw VulException("E_INTERFACE: unknown VUL pin " + pin);
        }
    }
    for (const auto &[pin,shape] : def.inactive_pins) {
        if (!actual.insert(pin).second)
            throw VulException("E_INTERFACE: duplicate inactive pin " + pin);
        string value;
        if (shape.input) value = shape.array ? "'{default:'0}" : "'0";
        bindings.push_back("." + pin + "(" + value + ")");
    }
    string parameters;
    for (const auto &[parameter, value] : def.rtl_parameters) {
        if (!parameters.empty()) parameters += ", ";
        auto literal = std::to_string(value);
        if (value < std::numeric_limits<int32_t>::min()) literal.insert(1, "64'sd");
        else if (value > std::numeric_limits<int32_t>::max()) literal.insert(0, "64'sd");
        parameters += "." + parameter + "(" + literal + ")";
    }
    vector<string> lines;
    lines.reserve(bindings.size() + 2);
    lines.push_back(def.rtl_module + (parameters.empty() ? "" : " #(" + parameters + ")") +
                    " " + instance + " (\n");
    for (size_t i = 0; i < bindings.size(); ++i)
        lines.push_back("  " + bindings[i] + (i + 1 == bindings.size() ? "\n" : ",\n"));
    lines.push_back(");\n");
    return lines;
}

namespace {
using PinShapes = std::map<string,string>;

PinShapes writeWrapper(const Definition &def, const Json &spec,
                        const fs::path &wrapper, const string &top) {
    std::ofstream out(wrapper);
    out << "`timescale 1ns/1ps\nmodule " << top << ";\n";
    vector<string> bindings;
    PinShapes expected;
    for (const auto &pin : svPins(spec)) {
        const auto name = pin.at("name").get<string>();
        const auto port = mapped(def, name);
        const auto signal = "p" + std::to_string(bindings.size());
        const auto count = pin.at("count").get<uint32_t>();
        const auto width = pin.at("width").get<uint32_t>();
        expected[port] = pin.at("input").get<bool>() ? "input" : "output";
        if (count) expected[port] += "[0:" + std::to_string(count - 1) + "]";
        out << "wire ";
        if (width > 1) out << "[" << width-1 << ":0] ";
        out << signal;
        if (count) out << " [" << count << "]";
        out << ";\n";
        bindings.push_back("." + name + "(" + signal + ")");
    }
    for (const auto &[name, value] : def.pins)
        if (tie(value)) expected[name] = "input";
    for (const auto &[name, shape] : def.inactive_pins) {
        expected[name] = shape.input ? "input" : "output";
        if (shape.array) expected[name] += "[0:0]";
    }
    for (const auto &line : svInstance(def, "dut", std::move(bindings))) out << line;
    if (!(out << "endmodule\n" << std::flush))
        throw VulException("Cannot write Verilator interface check");
    return expected;
}

// Verilator lint does not diagnose an output accidentally declared as input.
// Read the elaborated instance, following its specialized type after parameter
// substitution. No parsing of SV source or assumptions about declaration style.
PinShapes jsonPinShapes(const fs::path &file, const string &top) {
    std::ifstream in(file);
    auto tree = Json::parse(in);
    const auto &modules = tree.at("modulesp");
    // Verilator checks packed widths and scalar/array mismatches during
    // elaboration. Also check unpacked ranges: [N] and [N-1:0] have opposite
    // lane order, and even distinct array lengths can pass width checking.
    std::map<string,string> arrays;
    for (const auto &table : tree.at("miscsp")) {
        if (table.at("type") != "TYPETABLE") continue;
        for (const auto &type : table.at("typesp"))
            if (type.at("type") == "UNPACKARRAYDTYPE")
                arrays[type.at("addr").get<string>()] = type.at("declRange").get<string>();
    }
    string target;
    for (const auto &module : modules) {
        if (module.at("name") != top) continue;
        for (const auto &item : module.at("stmtsp"))
            if (item.at("type") == "CELL" && item.at("name") == "dut")
                target = item.at("modp").get<string>();
    }
    PinShapes result;
    for (const auto &module : modules) {
        if (module.at("addr") != target) continue;
        for (const auto &item : module.at("stmtsp")) {
            if (item.at("type") != "VAR" || item.at("direction") == "NONE") continue;
            auto dir = item.at("direction").get<string>();
            if (dir == "INPUT") dir = "input";
            if (dir == "OUTPUT") dir = "output";
            result[item.at("name").get<string>()] = dir + arrays[item.at("dtypep").get<string>()];
        }
    }
    return result;
}

// Older Verilator installations expose the same elaborated ports as XML.
PinShapes xmlPinShapes(const fs::path &file, const string &top) {
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
        xmlReadFile(file.c_str(), nullptr, XML_PARSE_NONET), xmlFreeDoc);
    if (!doc) throw VulException("Invalid Verilator XML");
    auto attr = [](xmlNode *node, const char *name) -> string {
        auto value = xmlGetProp(node, BAD_CAST name);
        if (!value) return {};
        string result(reinterpret_cast<const char *>(value));
        xmlFree(value);
        return result;
    };
    PinShapes result;
    auto root = xmlDocGetRootElement(doc.get());
    for (auto list = root->children; list; list = list->next) {
        if (!xmlStrEqual(list->name, BAD_CAST "netlist")) continue;
        string target;
        std::map<string,string> arrays;
        for (auto mod = list->children; mod; mod = mod->next) {
            if (attr(mod,"name") == top) {
                for (auto inst = mod->children; inst; inst = inst->next)
                    if (attr(inst,"name") == "dut") target = attr(inst,"defName");
            }
            if (!xmlStrEqual(mod->name, BAD_CAST "typetable")) continue;
            for (auto type = mod->children; type; type = type->next) {
                if (!xmlStrEqual(type->name, BAD_CAST "unpackarraydtype")) continue;
                auto range = xmlFirstElementChild(type);
                if (!range) continue;
                string bounds;
                for (auto c = xmlFirstElementChild(range); c; c = xmlNextElementSibling(c)) {
                    auto value = attr(c,"name");
                    const auto pos = value.find('h');
                    if (pos == string::npos) continue;
                    if (!bounds.empty()) bounds += ":";
                    bounds += std::to_string(std::stoull(value.substr(pos+1),nullptr,16));
                }
                arrays[attr(type,"id")] = "[" + bounds + "]";
            }
        }
        for (auto mod = list->children; mod; mod = mod->next) {
            if (attr(mod,"name") != target) continue;
            for (auto pin = mod->children; pin; pin = pin->next) {
                const auto dir = attr(pin,"dir");
                if (!dir.empty()) result[attr(pin,"name")] = dir + arrays[attr(pin,"dtype_id")];
            }
        }
    }
    return result;
}

PinShapes elaborate(const Package &pkg, const Implementation &impl, const fs::path &work,
                     const fs::path &wrapper, const string &top) {
    // Compile from precisely the files that will ship, preserving order and
    // the include root. An undeclared adjacent header must not mask a defect.
    pkg.copyFiles(impl.files, work);
    const auto root = work / pkg.outputPath();
    const auto log = work / "verilator.log";
    for (bool json : {true,false}) {
        const auto report = work / (json ? "pins.json" : "pins.xml");
        vector<string> args{"verilator", "-Wno-fatal", "-Werror-PINMISSING", "-Werror-WIDTH",
            "--top-module", top, "-I" + root.string(),
            json ? "--json-only" : "--xml-only", json ? "--json-only-output" : "--xml-output",
            report.string()};
        for (const auto &source : impl.files.sources) args.push_back((root / source).string());
        args.push_back(wrapper.string());
        auto messages = [&] {
            std::ifstream stream(log);
            return string(std::istreambuf_iterator<char>(stream), {});
        };
        try {
            detail::runProcess(std::move(args), work, 60, log);
        } catch (const VulException &error) {
            auto text = messages();
            if (json && text.find("Invalid option: --json-only") != string::npos) continue;
            throw VulException("Verilator " + error.getError().msg + "\n" + text);
        }
        return json ? jsonPinShapes(report,top) : xmlPinShapes(report,top);
    }
    throw VulException("Verilator did not elaborate " + top);
}
} // namespace

void validateSV(const Instance &m, const Definition &def, const Json &request) {
    const auto &pkg = *m.component->package;
    if (pkg.legacy) return;
    auto dir = detail::temporaryDirectory(fs::temp_directory_path());
    auto top = "VulCheck" + std::to_string(def.id.value);
    const auto wrapper = *dir / "validate.sv";
    try {
        auto expected = writeWrapper(def,request.at("spec"),wrapper,top);
        auto actual = elaborate(pkg,m.component->implementation,*dir,wrapper,top);
        for (const auto &[name,direction] : expected) {
            auto it = actual.find(name);
            if (it == actual.end()) throw VulException("missing pin " + name);
            if (it->second != direction)
                throw VulException(name + " expected " + direction + ", actual " + it->second);
        }
    } catch (const std::exception &error) {
        const auto *vul = dynamic_cast<const VulException *>(&error);
        throw VulException("E_INTERFACE: " + pkg.module + "::" + def.provider + " (" + def.rtl_module +
                           ") at " + m.concatInstancePath("::", true) + ": " +
                           (vul ? vul->getError().msg : error.what()));
    }
}

} // namespace vulcomponent
