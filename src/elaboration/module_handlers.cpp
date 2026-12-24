// Copyright (c) 2025 Meng Chengzhen, in Shandong University
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "module_handlers.hpp"

#include "vulir/arguments.hpp"
#include "vulir/diagnostic.hpp"
#include "ports.hpp"
#include "apiinline/utils.hpp"
#include "../stringop.hpp"
#include <algorithm>

using vulir::Declaration;
using namespace stringop;

static pair<string, string> attribute(const Declaration &entry, size_t index) {
    auto attr = parseKeyValueArg(entry.args.at(index));
    if (!attr) vulir::raiseDiagnostic(vulir::failure(vulir::ErrorCode::IR_SCHEMA, "malformed attribute on " + entry.id));
    return *attr;
}

VCPPModuleHandlerRegistry& VCPPModuleHandlerRegistry::instance() {
    static VCPPModuleHandlerRegistry registry;
    return registry;
}

bool VCPPModuleHandlerRegistry::register_handler(std::unique_ptr<VCPPModuleHandler> handler) {
    std::string handler_name = handler->name();
    if (handlers_.count(handler_name) > 0) {
        return false;
    }
    handlers_[handler_name] = std::move(handler);
    return true;
}

void vulir::checkNestedDeclarations(const Declaration &entry, const string &file) {
    const auto &handler_name = entry.name;
    // Nested declarations in C++ bodies would otherwise bypass the module
    // registry and reach the generated compiler as unresolved identifiers.
    if (handler_name != "STAGED_PIPELINE" && std::any_of(entry.body.begin(), entry.body.end(),
        [](const string &s) { return s.find("PIPEVAR") != string::npos ||
            s.find("STAGE") != string::npos || s.find("STATE") != string::npos; })) {
        string code;
        for (const auto &line : entry.body) code += line + "\n";
        auto tokens = apiinline::tokenizeWithLibclang(code);
        for (size_t i = 0; i + 1 < tokens.size(); ++i) {
            const auto &kind = tokens[i].spelling;
            if (tokens[i+1].spelling != "(" || (kind != "STAGED_PIPELINE" && kind != "STAGE" &&
                kind != "PIPEVAR" && kind != "STATE")) continue;
            if (i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "->" ||
                      tokens[i-1].spelling == "::")) continue;
            const auto start = tokens[i].start;
            auto pos = entry.body_pos.at(std::count(code.begin(), code.begin() + start, '\n'));
            pos.column += start - (code.rfind('\n', start) + 1);
            const auto loc = debugLocation(file, pos);
            throw VulException("E_SP_POS: misplaced " + kind + " in " + handler_name + " at " +
                loc.file + ":" + std::to_string(loc.line) + ":" + std::to_string(loc.column));
        }
    }
}

void VCPPModuleHandlerRegistry::run(VCPPModuleContext &context, const Declaration &entry) {
    std::string handler_name = entry.name;
    if (handler_name == "PIPEVAR" || handler_name == "STATE" || handler_name == "STAGE")
        throw VulException("E_SP_POS: misplaced " + handler_name + " " + entry.args.at(0) +
                           " at " + context.temp.filepath + " " + context.getOriginalPosition(entry.pos));
    vulir::checkNestedDeclarations(entry, context.temp.filepath);
    if (handlers_.count(handler_name) == 0) {
        throw VulException("No handler registered for macro: " + entry.name + " at " + context.getOriginalPosition(entry.pos));
    }
    handlers_[handler_name]->run(context, entry);
}

class VCPPModuleREGISTER : public VCPPModuleHandler {
public:
    virtual string name() const { return "REGISTER"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 2) {
            throw VulException("REGISTER requires at least 2 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulTempRegister reg;
        reg.declaration_loc = context.toDebugLoc(entry.pos);
        reg.name = entry.args[0];
        reg.type = entry.args[1];
        context.declareName(reg.name, "REGISTER", entry);
        for (size_t i = 2; i < entry.args.size(); ++i) {
            const auto [key, value] = attribute(entry, i);
            if (key == "ports") reg.portnum = value;
            else if (key == "dims") appendDimList(reg.dims, value);
        }
        reg.reset_codelines = entry.body;
        reg.reset_codelines_debug = context.bodyDebugLocs(entry);
        context.temp.registers.push_back(std::move(reg));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleREGISTER> _auto_register_REGISTER_handler;

class VCPPModulePIPELINE : public VCPPModuleHandler {
public:
    string name() const override { return "PIPELINE"; }
    void run(VCPPModuleContext &context, const Declaration &entry) override {
        if (!entry.has_body)
            throw VulException("PIPELINE requires a module implementation body at " + context.getOriginalPosition(entry.pos));
        VulTempPipeline pipe;
        pipe.declaration_loc = context.toDebugLoc(entry.pos);
        pipe.name = entry.args.at(0);
        pipe.latency = entry.args.at(1);
        pipe.decomp = entry.args.at(2).empty() ? "0" : entry.args.at(2);
        context.declareName(pipe.name, "PIPELINE", entry);
        int inputs = 0, outputs = 0, iv = 0, ov = 0;
        for (const auto &endpoint : entry.endpoints) {
            const auto &kind = endpoint.name;
            if (kind == "PIPELINE_REQUEST") {
                if (!pipe.requests.emplace(endpoint.args[0], endpoint.args[1]).second)
                    throw VulException("Duplicate PIPELINE REQUEST: " + endpoint.args[0]);
                continue;
            }
            VulTempRegister reg;
            reg.declaration_loc = context.toDebugLoc(endpoint.pos);
            reg.name = endpoint.args.at(0);
            reg.type = (kind == "IREG" || kind == "OREG") ? endpoint.args.at(1) : "bool";
            reg.role = kind == "IREG" ? VulRegisterRole::Input : kind == "OREG" ? VulRegisterRole::Output : kind == "IVALID" ? VulRegisterRole::InputValid : VulRegisterRole::OutputValid;
            inputs += kind == "IREG"; outputs += kind == "OREG"; iv += kind == "IVALID"; ov += kind == "OVALID";
            for (size_t j = (kind == "IREG" || kind == "OREG") ? 2 : 1; j < endpoint.args.size(); ++j) {
                const auto [key, value] = attribute(endpoint, j);
                if (key == "ports") reg.portnum = value;
            }
            reg.reset_codelines = endpoint.body;
            reg.reset_codelines_debug = context.bodyDebugLocs(endpoint);
            context.declareName(reg.name, kind, endpoint);
            pipe.endpoints.push_back(reg.name);
            context.temp.registers.push_back(std::move(reg));
        }
        if (pipe.requests.empty() && (!inputs || !outputs)) throw VulException("PIPELINE requires at least one IREG and one OREG");
        if (iv > 1 || ov > 1 || (iv != ov && (pipe.requests.empty() || ov)))
            throw VulException("PIPELINE requires exactly one IVALID and one OVALID, or neither (request pipelines may omit OVALID)");
        pipe.codelines = entry.body;
        pipe.codelines_debug = context.bodyDebugLocs(entry);
        context.temp.pipelines.push_back(std::move(pipe));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModulePIPELINE> _auto_register_PIPELINE_handler;

class VCPPModuleWIRE : public VCPPModuleHandler {
public:
    virtual string name() const { return "WIRE"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 2) {
            throw VulException("WIRE requires exactly 2 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulTempWire wire;
        wire.name = entry.args[0];
        wire.type = entry.args[1];
        context.declareName(wire.name, "WIRE", entry);
        wire.reset_codelines = entry.body;
        wire.reset_codelines_debug = context.bodyDebugLocs(entry);
        context.temp.wires.push_back(std::move(wire));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleWIRE> _auto_register_WIRE_handler;

class VCPPModuleREQUEST : public VCPPModuleHandler {
public:
    virtual string name() const { return "REQUEST"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.empty()) {
            throw VulException("REQUEST requires at least 1 argument at " + context.getOriginalPosition(entry.pos));
        }
        VulBoundPort req;
        req.name = entry.args[0];
        req.has_handshake = false;
        context.declareName(req.name, "REQUEST", entry);
        VulErrorContextGuard _err{"Processing REQUEST '" + req.name + "' at " + context.getOriginalPosition(entry.pos)};
        ReqServParseOptions options;
        options.allow_handshake = true;
        options.allow_dims = true;
        bindSignature(entry, req, options);
        if (options.handshake.has_value()) {
            req.has_handshake = *options.handshake;
        }
        context.temp.requests.push_back(std::move(req));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleREQUEST> _auto_register_REQUEST_handler;

class VCPPModuleSERVICE : public VCPPModuleHandler {
public:
    virtual string name() const { return "SERVICE"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.empty()) {
            throw VulException("SERVICE requires at least 1 argument at " + context.getOriginalPosition(entry.pos));
        }
        VulTempServ serv;
        serv.name = entry.args[0];
        serv.is_declaration = !entry.has_body;
        serv.has_handshake = false;
        context.declareServiceName(serv.name, serv.is_declaration, entry);
        serv.cond = "";
        serv.priority = "";
        serv.codelines = entry.body;
        serv.codelines_debug = context.bodyDebugLocs(entry);
        VulErrorContextGuard _err{
            string("Processing SERVICE ") + (serv.is_declaration ? "declaration" : "implementation") +
            " '" + serv.name + "' at " + context.getOriginalPosition(entry.pos)
        };
        ReqServParseOptions options;
        options.allow_handshake = true;
        options.allow_ready = true;
        options.allow_priority = true;
        options.allow_dims = true;
        bindSignature(entry, serv, options);
        if (options.handshake.has_value()) {
            serv.has_handshake = *options.handshake;
        }
        if (options.ready.has_value()) {
            if (serv.is_declaration) {
                throw VulException("SERVICE declaration cannot specify ready=<condition> at " + context.getOriginalPosition(entry.pos));
            }
            if (options.handshake.has_value() && !*options.handshake) {
                throw VulException("SERVICE ready=<condition> conflicts with handshake=0 at " + context.getOriginalPosition(entry.pos));
            }
            serv.cond = *options.ready;
            serv.cond_debug = context.toDebugLoc(entry.pos);
            serv.has_handshake = true;
        }
        if (!serv.is_declaration && serv.has_handshake && serv.cond.empty()) {
            throw VulException("SERVICE with handshake=1 requires ready=<condition> at " + context.getOriginalPosition(entry.pos));
        }
        if (options.priority.has_value()) {
            serv.priority = *options.priority;
        }
        context.temp.services.push_back(std::move(serv));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleSERVICE> _auto_register_SERVICE_handler;

class VCPPModuleQUERY : public VCPPModuleHandler {
public:
    virtual string name() const { return "QUERY"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        VulTempQuery query;
        query.name = entry.args[0];
        query.ret_type = entry.args[1];
        if (entry.args.size() == 3) query.debug = parseBoolAttribute("debug", entry.args[2]);
        query.is_declaration = !entry.has_body;
        query.source_loc = context.toDebugLoc(entry.pos);
        context.declareLogicName(query.name, "QUERY", query.is_declaration, entry);
        query.codelines = entry.body;
        query.codelines_debug = context.bodyDebugLocs(entry);
        VulErrorContextGuard _err{"Processing QUERY '" + query.name + "' at " + context.getOriginalPosition(entry.pos)};
        context.temp.queries.push_back(std::move(query));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleQUERY> _auto_register_QUERY_handler;

// Copy the selected declaration after WHEN and generic binding have run.
// The normal transaction checks and backends consume exactly the same IR as
// an explicit SERVICE/QUERY body, with locations pointing into the body file.
template<bool Service>
class InheritedImplementation : public VCPPModuleHandler {
public:
    string name() const override { return Service ? "SERVICE_IMPL" : "QUERY_IMPL"; }
    void run(VCPPModuleContext &context, const Declaration &entry) override {
        const auto &id = entry.args.at(0);
        const string kind = Service ? "SERVICE" : "QUERY";
        VulErrorContextGuard guard("E_INTERFACE: " + name() + "(" + id + ") at " +
                                   context.getOriginalPosition(entry.pos));
        const auto decl = context.logic_names.find(id);
        if (decl == context.logic_names.end() || !decl->second.has_declaration ||
            context.local_names.at(id) != kind)
            throw VulException("E_INTERFACE: no active " + kind + " declaration for '" + id + "'");
        context.declareLogicName(id,kind,false,entry);
        const auto index = decl->second.declaration_index;
        if constexpr (Service) {
            auto impl = context.temp.services.at(index);
            const bool ready = entry.args.size() == 2;
            if (impl.has_handshake != ready) {
                throw VulException(impl.has_handshake ?
                    "E_INTERFACE: inherited handshake requires ready=<condition>" :
                    "E_INTERFACE: ready=<condition> requires handshake=true in the declaration");
            }
            if (ready) {
                impl.cond = attribute(entry, 1).second;
                impl.cond_debug = context.toDebugLoc(entry.pos);
            }
            impl.is_declaration = false;
            impl.codelines = entry.body;
            impl.codelines_debug = context.bodyDebugLocs(entry);
            context.temp.services.push_back(std::move(impl));
        } else {
            auto impl = context.temp.queries.at(index);
            impl.is_declaration = false;
            impl.source_loc = context.toDebugLoc(entry.pos);
            impl.codelines = entry.body;
            impl.codelines_debug = context.bodyDebugLocs(entry);
            context.temp.queries.push_back(std::move(impl));
        }
    }
};
static VCPPModuleAutoRegisterHandler<InheritedImplementation<true>> inheritedService;
static VCPPModuleAutoRegisterHandler<InheritedImplementation<false>> inheritedQuery;

class VCPPModuleTICK_IMPL : public VCPPModuleHandler {
public:
    virtual string name() const { return "TICK_IMPL"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 0) {
            throw VulException("TICK_IMPL does not take any arguments at " + context.getOriginalPosition(entry.pos));
        }
        auto &tick = context.temp.tick_blocks.emplace_back();
        tick.codelines = entry.body;
        tick.declaration_loc = context.toDebugLoc(entry.pos);
        tick.codelines_debug = context.bodyDebugLocs(entry);
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleTICK_IMPL> _auto_register_TICK_IMPL_handler;

class VCPPModuleCHILD_INSTANCE : public VCPPModuleHandler {
public:
    virtual string name() const { return "CHILD_INSTANCE"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 2) {
            throw VulException("CHILD_INSTANCE requires at least 2 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulTempInstance inst;
        inst.name = entry.args[1];
        inst.module_name = entry.args[0];
        context.declareName(inst.name, "CHILD_INSTANCE", entry);
        for (size_t i = 2; i < entry.args.size(); ++i) {
            const string &param_override_raw = entry.args[i];
            auto attr = parseKeyValueArg(param_override_raw);
            if (!attr) {
                throw VulException("invalid parameter override '" + param_override_raw + "' at " + context.getOriginalPosition(entry.pos));
            }
            if (attr->first == "dims") {
                appendDimList(inst.array_dims, attr->second);
                continue;
            }
            if (attr->first == "clock_domain") {
                const auto &id = attr->second;
                if (id.empty() || !std::isalpha(static_cast<unsigned char>(id.front())) ||
                    !std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; }) ||
                    id.find("__") != string::npos)
                    throw VulException("Invalid clock_domain identifier: " + id);
                inst.clock_domain = id;
                continue;
            }
            if (attr->first == "clock_phase") {
                inst.clock_phase = attr->second;
                continue;
            }
            if (attr->first == "clock_div") {
                if (!inst.clock_div.empty() || attr->second.empty())
                    throw VulException("Invalid or duplicate CHILD_INSTANCE clock_div");
                inst.clock_div = attr->second;
                continue;
            }
            throw VulException("Unexpected child attribute: " + attr->first);
        }
        context.temp.instances.push_back(std::move(inst));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleCHILD_INSTANCE> _auto_register_CHILD_INSTANCE_handler;

class VCPPModuleUSE_CHILD_SERVICE : public VCPPModuleHandler {
public:
    virtual string name() const { return "USE_CHILD_SERVICE"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 3) {
            throw VulException("USE_CHILD_SERVICE requires at least 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        vector<string> dims;
        bool has_dims = false;
        for (size_t i = 3; i < entry.args.size(); ++i) {
            auto attr = parseKeyValueArg(entry.args[i]);
            if (isAttrKey(attr, "dims")) {
                has_dims = true;
                appendDimList(dims, attr->second);
            }
        }
        VulTempChildServiceUse use;
        use.instance_expr = entry.args[0];
        use.service_name = entry.args[1];
        use.alias_name = entry.args[2];
        use.signature.name = use.alias_name;
        use.signature.fields = entry.fields;
        use.dims = std::move(dims);
        use.has_dims = has_dims;
        context.declareName(use.alias_name, "USE_CHILD_SERVICE", entry);
        context.temp.child_service_uses.push_back(std::move(use));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleUSE_CHILD_SERVICE> _auto_register_USE_CHILD_SERVICE_handler;

class VCPPModuleUSE_CHILD_QUERY : public VCPPModuleHandler {
public:
    virtual string name() const { return "USE_CHILD_QUERY"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 4) {
            throw VulException("USE_CHILD_QUERY requires at least 4 arguments at " + context.getOriginalPosition(entry.pos));
        }
        vector<string> dims;
        bool has_dims = false;
        for (size_t i = 4; i < entry.args.size(); ++i) {
            auto attr = parseKeyValueArg(entry.args[i]);
            if (isAttrKey(attr, "dims")) {
                has_dims = true;
                appendDimList(dims, attr->second);
            }
        }
        VulTempChildQueryUse use;
        use.instance_expr = entry.args[0];
        use.query_name = entry.args[1];
        use.alias_name = entry.args[2];
        use.ret_type = entry.args[3];
        use.dims = std::move(dims);
        use.has_dims = has_dims;
        context.declareName(use.alias_name, "USE_CHILD_QUERY", entry);
        context.temp.child_query_uses.push_back(std::move(use));
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleUSE_CHILD_QUERY> _auto_register_USE_CHILD_QUERY_handler;

class VCPPModuleCONNECT_CR_CS : public VCPPModuleHandler {
public:
    virtual string name() const { return "CONNECT_CR_CS"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 4) {
            throw VulException("CONNECT_CR_CS requires exactly 4 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulReqServConnection conn;
        conn.source_loc = context.toDebugLoc(entry.pos);
        conn.req_instance = entry.args[0];
        conn.req_name = entry.args[1];
        conn.serv_instance = entry.args[2];
        conn.serv_name = entry.args[3];
        context.temp.req_connections.push_back(std::move(conn));
    }
};

class VCPPModuleCONNECT_CR_S : public VCPPModuleHandler {
public:
    virtual string name() const { return "CONNECT_CR_S"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 3) {
            throw VulException("CONNECT_CR_S requires exactly 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulReqServConnection conn;
        conn.source_loc = context.toDebugLoc(entry.pos);
        conn.req_instance = entry.args[0];
        conn.req_name = entry.args[1];
        conn.serv_instance = "";
        conn.serv_name = entry.args[2];
        context.temp.req_connections.push_back(std::move(conn));
    }
};

class VCPPModuleCONNECT_CR_R : public VCPPModuleHandler {
public:
    virtual string name() const { return "CONNECT_CR_R"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 3) {
            throw VulException("CONNECT_CR_R requires exactly 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulReqServConnection conn;
        conn.source_loc = context.toDebugLoc(entry.pos);
        conn.req_instance = entry.args[0];
        conn.req_name = entry.args[1];
        conn.serv_instance = "";
        conn.serv_name = entry.args[2];
        context.temp.req_connections.push_back(std::move(conn));
    }
};

class VCPPModuleCONNECT_S_CS : public VCPPModuleHandler {
public:
    virtual string name() const { return "CONNECT_S_CS"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 3) {
            throw VulException("CONNECT_S_CS requires exactly 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulReqServConnection conn;
        conn.source_loc = context.toDebugLoc(entry.pos);
        conn.req_instance = "";
        conn.req_name = entry.args[0];
        conn.serv_instance = entry.args[1];
        conn.serv_name = entry.args[2];
        context.temp.req_connections.push_back(std::move(conn));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleCONNECT_CR_CS> _auto_register_CONNECT_CR_CS_handler;
static VCPPModuleAutoRegisterHandler<VCPPModuleCONNECT_CR_S> _auto_register_CONNECT_CR_S_handler;
static VCPPModuleAutoRegisterHandler<VCPPModuleCONNECT_CR_R> _auto_register_CONNECT_CR_R_handler;
static VCPPModuleAutoRegisterHandler<VCPPModuleCONNECT_S_CS> _auto_register_CONNECT_S_CS_handler;

class VCPPModuleBRAM : public VCPPModuleHandler {
public:
    virtual string name() const { return "BRAM"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 3) {
            throw VulException("BRAM requires at least 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulTempBRAM bram;
        bram.name = entry.args[0];
        bram.data_type = entry.args[1];
        context.declareName(bram.name, "BRAM", entry);
        bram.addr_size = entry.args[2];
        bram.read_ports = "1";
        bram.write_ports = "1";
        for (size_t i = 3; i < entry.args.size(); ++i) {
            auto attr = parseKeyValueArg(entry.args[i]);
            if (isAttrKey(attr, "read_ports")) {
                ensureAttrValue("BRAM", attr->first, attr->second);
                bram.read_ports = trim(attr->second);
            } else if (isAttrKey(attr, "write_ports")) {
                ensureAttrValue("BRAM", attr->first, attr->second);
                bram.write_ports = trim(attr->second);
            } else if (isAttrKey(attr, "mode")) {
                ensureAttrValue("BRAM", attr->first, attr->second);
                const string mode = trim(attr->second);
                if (mode == "1rw") {
                    bram.mode_1rw = true;
                } else if (mode == "generic") {
                    bram.mode_1rw = false;
                } else {
                    throw VulException("BRAM mode must be 'generic' or '1rw' at " + context.getOriginalPosition(entry.pos));
                }
            } else if (attr) {
                throw VulException("BRAM has unknown attribute '" + attr->first + "' at " + context.getOriginalPosition(entry.pos));
            }
        }
        context.temp.brams.push_back(std::move(bram));
    }
};

class VCPPModuleROM : public VCPPModuleHandler {
public:
    virtual string name() const { return "ROM"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 3) {
            throw VulException("ROM requires at least 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulTempDigitalROM rom;
        rom.name = entry.args[0];
        rom.data_width = entry.args[1];
        context.declareName(rom.name, "ROM", entry);
        rom.addr_size = entry.args[2];
        rom.read_ports = "1";
        for (size_t i = 3; i < entry.args.size(); ++i) {
            auto attr = parseKeyValueArg(entry.args[i]);
            if (isAttrKey(attr, "read_ports")) {
                ensureAttrValue("ROM", attr->first, attr->second);
                rom.read_ports = trim(attr->second);
            } else if (isAttrKey(attr, "init")) {
                ensureAttrValue("ROM", attr->first, attr->second);
                rom.init_path = attr->second;
            } else if (attr) {
                throw VulException("ROM has unknown attribute '" + attr->first + "' at " + context.getOriginalPosition(entry.pos));
            }
        }
        if (rom.init_path.empty()) {
            throw VulException("ROM requires init=<path> at " + context.getOriginalPosition(entry.pos));
        }
        context.temp.roms.push_back(std::move(rom));
    }
};

template<bool HasValue>
class VCPPModulePriorityQueue : public VCPPModuleHandler {
public:
    string name() const override { return HasValue ? "PRIORITYMAP" : "PRIORITYQUEUE"; }
    void run(VCPPModuleContext &context, const Declaration &entry) override {
        if (entry.has_body) throw VulException(name() + " does not accept a body");
        VulTempPriorityQueue q;
        q.name = entry.args[0];
        context.declareName(q.name, name(), entry);
        q.key = entry.args[1];
        if (HasValue) q.value = entry.args[2];
        q.depth = entry.args[HasValue ? 3 : 2];
        for (size_t i = HasValue ? 4 : 3; i < entry.args.size(); ++i) {
            const auto [key, value] = attribute(entry, i);
            if (key == "read_ports") q.read_ports = value;
            else if (key == "write_ports") q.write_ports = value;
            else if (key == "priority_bits") q.priority_bits = value;
            else if (key == "order") q.order = value;
            else if (key == "mode") q.mode = value;
        }
        if (entry.hash) {
            q.hash_type = entry.hash->type;
            q.hash_expr = entry.hash->expr;
        }
        context.temp.priority_queues.push_back(std::move(q));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModulePriorityQueue<false>> register_priority_queue;
static VCPPModuleAutoRegisterHandler<VCPPModulePriorityQueue<true>> register_priority_map;

class VCPPModuleIDPool : public VCPPModuleHandler {
public:
    string name() const override { return "IDPOOL"; }
    void run(VCPPModuleContext &context, const Declaration &entry) override {
        if (entry.has_body) throw VulException("IDPOOL does not accept a body");
        VulTempIDPool pool;
        pool.name = entry.args[0];
        context.declareName(pool.name, name(), entry);
        pool.size = entry.args[1];
        for (size_t i = 2; i < entry.args.size(); ++i) {
            const auto [key, value] = attribute(entry, i);
            if (key == "alloc_ports") pool.alloc_ports = value;
            else if (key == "free_ports") pool.free_ports = value;
            else if (key == "policy") pool.policy = value;
            else if (key == "mode") pool.mode = value;
        }
        context.temp.id_pools.push_back(std::move(pool));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleIDPool> register_id_pool;

class VCPPModuleLinkedList : public VCPPModuleHandler {
public:
    string name() const override { return "LINKEDLIST"; }
    void run(VCPPModuleContext &context, const Declaration &entry) override {
        if (entry.has_body) throw VulException("LINKEDLIST does not accept a body");
        VulTempLinkedList list;
        list.name = entry.args[0];
        context.declareName(list.name, name(), entry);
        list.type = entry.args[1];
        list.depth = entry.args[2];
        for (size_t i = 3; i < entry.args.size(); ++i) {
            const auto [key, value] = attribute(entry, i);
            if (key == "read_ports") list.read_ports = value;
            else if (key == "write_ports") list.write_ports = value;
            else if (key == "mode") list.mode = value;
            else if (key == "head_read_ports") list.head_reads = value;
            else if (key == "tail_read_ports") list.tail_reads = value;
            else if (key == "head_write_ports") list.head_writes = value;
            else if (key == "tail_write_ports") list.tail_writes = value;
            else if (key == "head_mode") list.head_mode = value;
            else if (key == "tail_mode") list.tail_mode = value;
            else if (key == "end_priority") list.end_priority = value;
        }
        context.temp.linked_lists.push_back(std::move(list));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleLinkedList> register_linked_list;

template<bool Sync, bool HasValue>
class VCPPModuleMap : public VCPPModuleHandler {
public:
    string name() const override {
        return Sync ? (HasValue ? "SYNCMAP" : "SYNCSET") : (HasValue ? "MAP" : "SET");
    }
    void run(VCPPModuleContext &context, const Declaration &entry) override {
        if (entry.has_body) throw VulException(name() + " does not accept a body");
        VulTempMap table;
        table.sync = Sync;
        table.name = entry.args[0];
        context.declareName(table.name, name(), entry);
        table.key = entry.args[1];
        if (HasValue) table.value = entry.args[2];
        for (size_t i = HasValue ? 3 : 2; i < entry.args.size(); ++i) {
            const auto [key, value] = attribute(entry, i);
            if (key == "ways") table.ways = value;
            else if (key == "sets") table.sets = value;
            else if (key == "read_ports") table.read_ports = value;
            else if (key == "write_ports") table.write_ports = value;
            else if (key == "policy") table.policy = value;
            else if (key == "mode") table.mode = value;
        }
        if (entry.hash) {
            table.hash_type = entry.hash->type;
            table.hash_expr = entry.hash->expr;
        }
        context.temp.maps.push_back(std::move(table));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleMap<false, false>> register_set;
static VCPPModuleAutoRegisterHandler<VCPPModuleMap<false, true>> register_map;
static VCPPModuleAutoRegisterHandler<VCPPModuleMap<true, false>> register_syncset;
static VCPPModuleAutoRegisterHandler<VCPPModuleMap<true, true>> register_syncmap;

class VCPPModuleQUEUE : public VCPPModuleHandler {
public:
    virtual string name() const { return "QUEUE"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() < 3) {
            throw VulException("QUEUE requires at least 3 arguments at " + context.getOriginalPosition(entry.pos));
        }
        VulTempQueue queue;
        queue.name = entry.args[0];
        queue.type = entry.args[1];
        context.declareName(queue.name, "QUEUE", entry);
        queue.depth = entry.args[2];
        queue.enq_width = "1";
        queue.deq_width = "1";
        for (size_t i = 3; i < entry.args.size(); ++i) {
            auto attr = parseKeyValueArg(entry.args[i]);
            if (isAttrKey(attr, "enq_width")) {
                ensureAttrValue("QUEUE", attr->first, attr->second);
                queue.enq_width = trim(attr->second);
            } else if (isAttrKey(attr, "deq_width")) {
                ensureAttrValue("QUEUE", attr->first, attr->second);
                queue.deq_width = trim(attr->second);
            } else if (attr) {
                throw VulException("QUEUE has unknown attribute '" + attr->first + "' at " + context.getOriginalPosition(entry.pos));
            }
        }
        context.temp.queues.push_back(std::move(queue));
    }
};

static VCPPModuleAutoRegisterHandler<VCPPModuleBRAM> _auto_register_BRAM_handler;
static VCPPModuleAutoRegisterHandler<VCPPModuleROM> _auto_register_ROM_handler;
static VCPPModuleAutoRegisterHandler<VCPPModuleQUEUE> _auto_register_QUEUE_handler;

class VCPPModuleHELPER : public VCPPModuleHandler {
public:
    virtual string name() const { return "HELPER"; }
    virtual void run(VCPPModuleContext &context, const Declaration &entry) {
        if (entry.args.size() != 0) {
            throw VulException("HELPER does not take any arguments at " + context.getOriginalPosition(entry.pos));
        }
        context.temp.helper_codes = entry.body;
        context.temp.helper_codes_debug = context.bodyDebugLocs(entry);
    }
};
static VCPPModuleAutoRegisterHandler<VCPPModuleHELPER> _auto_register_HELPER_handler;
