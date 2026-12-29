#include "session.hpp"
#include "component/package.hpp"
#include "component/generator_detail.hpp"
#include "vulir/static/pins.hpp"

#include <libxml/parser.h>
#include <fstream>
#include <limits>
#include <set>


namespace vulcomponent {

Json svPins(const Json &spec) {
    return vulir::statics::svPins(spec);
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
using PinShapes = std::map<string,string>;

PinShapes writeWrapper(const Definition &def, const Json &spec,
                        const fs::path &wrapper, const string &top) {
    std::ofstream out(wrapper);
    out << "`timescale 1ns/1ps\nmodule " << top << ";\n";
    vector<string> bindings;
    PinShapes expected;
    for (const auto &pin : svPins(spec)) {
        const auto name = pin.at("name").get<string>();
        const auto port = mappedSvPin(def, name);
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
        if (isSvTie(value)) expected[name] = "input";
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

void validateSV(const Instance &m, const Definition &def, const Json &request, const Selection &selected) {
    const auto &pkg = *selected.package;
    if (pkg.legacy) return;
    auto dir = detail::temporaryDirectory(fs::temp_directory_path());
    auto top = "VulCheck" + std::to_string(def.id.value);
    const auto wrapper = *dir / "validate.sv";
    try {
        auto expected = writeWrapper(def,request.at("spec"),wrapper,top);
        auto actual = elaborate(pkg,selected.implementation,*dir,wrapper,top);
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
