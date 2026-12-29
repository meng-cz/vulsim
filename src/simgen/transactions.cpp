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

#include "detail.hpp"
#include "emission/ports.hpp"
#include "debugmap.hpp"

namespace simgen {
namespace detail {

ServiceCallGuard::ServiceCallGuard(const string &module, const VulStaticReqServ &port) {
    const string name = "__service_called_" + port.name;
    const string type = port.is_arrayed ? "std::array<bool, " + std::to_string(port.array_size) + ">" : "bool";
    declaration = type + " " + name + "{};\n";
    clear = name + " = {};\n";
    flag = name + (port.is_arrayed ? "[IDX]" : "");
    message = "SERVICE '" + module + "::" + port.name + "' may only be called once per cycle";
    if (port.is_arrayed) message += " (for each array index)";
}

// Keep directives on distinct generated lines for source locations.
void ServiceCallGuard::emitDeclaration(vector<string> &out) const {
    out.insert(out.end(), {"#ifndef NDEBUG\n", declaration, "#endif\n"});
}

void ServiceCallGuard::emitClear(vector<string> &out) const {
    out.insert(out.end(), {"#ifndef NDEBUG\n", clear, "#endif\n"});
}

void ServiceCallGuard::emitCheck(vector<string> &out) const {
    // A rejected handshake also consumes this port's attempt for the cycle.
    out.push_back("#ifndef NDEBUG\n");
    out.push_back(CodeTab + "assert(!" + flag + " && \"" + message + "\");\n");
    out.push_back(CodeTab + flag + " = true;\n");
    out.push_back("#endif\n");
}

void emitTransactions(ModuleGenContext &ctx) {
    const auto &mod = ctx.mod;
    const auto &mod_class_name = ctx.mod_class_name;
    auto &decl_public_field = ctx.decl_public_field;
    auto &decl_private_field = ctx.decl_private_field;
    auto &impl_field = ctx.impl_field;
    auto &impl_field_debug = ctx.impl_field_debug;
    auto &impl_commit_field = ctx.impl_commit_field;
    auto &impl_sys_reset_field = ctx.impl_sys_reset_field;
    // generate request declarations
    for (const auto &req_entry : mod.requests) {
        const auto &req = req_entry.second;
        string rettype = req.returnType();
        string argnames = req.signatureArgNameList();
        string arglists = req.signatureArgOnly();
        const bool is_arrayed = req.is_arrayed;
        const string callname = is_arrayed ? portFlatName(req_entry.first) : req_entry.first;

        if (is_arrayed) {
            decl_private_field.push_back("template <uint32_t IDX>\n");
            decl_private_field.push_back(rettype + " " + callname + "(" + arglists + ");\n");
        } else {
            decl_private_field.push_back(rettype + " " + callname + "(" + arglists + ");\n");
        }
        decl_private_field.push_back(portRequestFacade(req));
        decl_private_field.push_back("\n");

        string target = wrapperName(mod, req_entry.first);
        if (mod.inArray()) {
            string index = "__vul_slot";
            if (is_arrayed) index = "size_t(__vul_slot) * " + std::to_string(req.array_size) + " + IDX";
            argnames = index + (argnames.empty() ? "" : ", " + argnames);
        } else if (is_arrayed) {
            target += "<IDX>";
        }
        if (is_arrayed) impl_field.push_back("template <uint32_t IDX>\n");
        impl_field.push_back(rettype + " " + mod_class_name + "::" + callname + "(" + arglists + ") {\n");
        const auto &trace = ctx.portTrace(req.name);
        trace.begin(impl_field, req);
        const string call = target + "(" + argnames + ")";
        if (ctx.parent_types.size() > 1)
            impl_field.push_back(CodeTab + "return std::visit([&](auto *p) { return p->" + call + "; }, __parent);\n");
        else
            impl_field.push_back(CodeTab + "return __parent->" + call + ";\n");
        trace.end(impl_field, req);
        impl_field.push_back("}\n");
        impl_field.push_back("\n");
    }

    // generate service declarations
    for (const auto &serv_entry : mod.services) {
        const auto &serv = serv_entry.second;
        const auto &trace = ctx.portTrace(serv.name);
        const ServiceCallGuard guard(mod.module_name, serv);
        string rettype = serv.returnType();
        string argnames = serv.signatureArgNameList();
        string arglists = serv.signatureArgOnly();
        const bool is_arrayed = serv.is_arrayed;

        guard.emitDeclaration(decl_private_field);
        guard.emitClear(impl_sys_reset_field);
        guard.emitClear(impl_commit_field);

        if (is_arrayed) {
            decl_public_field.push_back("template <uint32_t IDX = 0>\n");
            decl_public_field.push_back(rettype + " " + serv_entry.first + "(" + arglists + ");\n");
        } else {
            decl_public_field.push_back(rettype + " " + serv_entry.first + "(" + arglists + ");\n");
        }

        if (serv.port_dims.size() > 1) {
            string facade = portRequestFacade(serv);
            facade.erase(facade.find("}\n") + 2);
            const string flat = portFlatName(serv.name);
            size_t pos = facade.find(flat);
            if (pos != string::npos) facade.replace(pos, flat.size(), serv.name);
            decl_public_field.push_back(facade);
        }

        // implemented by logic block, or connented to child module's service
        auto lb_iter = mod.serv_logic_blocks.find(serv_entry.first);
        if (lb_iter != mod.serv_logic_blocks.end()) {
            if (rettype == "void") {
                if (is_arrayed) {
                    impl_field.push_back("template <uint32_t IDX>\n");
                }
                impl_field.push_back("void " + mod_class_name + "::" + serv_entry.first + "(" + arglists + ") {\n");
                guard.emitCheck(impl_field);
                trace.begin(impl_field, serv);
                vulDebugAppendLines(impl_field, impl_field_debug, lowerPortIndexDims(lb_iter->second.codelines, serv.port_dims, mod.connection_config), lb_iter->second.codelines_debug);
                trace.end(impl_field, serv);
                impl_field.push_back("}\n");
            } else {
                if (is_arrayed) {
                    decl_private_field.push_back("template <uint32_t IDX = 0>\n");
                    decl_private_field.push_back("bool __cond_" + serv_entry.first + "(" + arglists + ");\n");
                    decl_private_field.push_back("template <uint32_t IDX = 0>\n");
                    decl_private_field.push_back("void __impl_" + serv_entry.first + "(" + arglists + ");\n");
                } else {
                    decl_private_field.push_back("bool __cond_" + serv_entry.first + "(" + arglists + ");\n");
                    decl_private_field.push_back("void __impl_" + serv_entry.first + "(" + arglists + ");\n");
                }

                if (is_arrayed) {
                    impl_field.push_back("template <uint32_t IDX>\n");
                }
                impl_field.push_back("bool " + mod_class_name + "::" + serv_entry.first + "(" + arglists + ") {\n");
                guard.emitCheck(impl_field);
                trace.begin(impl_field, serv);
                if (is_arrayed) {
                    impl_field.push_back(CodeTab + "bool cond = __cond_" + serv_entry.first + "<IDX>(" + argnames + ");\n");
                    impl_field.push_back(CodeTab + "if (cond) __impl_" + serv_entry.first + "<IDX>(" + argnames + ");\n");
                } else {
                    impl_field.push_back(CodeTab + "bool cond = __cond_" + serv_entry.first + "(" + argnames + ");\n");
                    impl_field.push_back(CodeTab + "if (cond) __impl_" + serv_entry.first + "(" + argnames + ");\n");
                }
                impl_field.push_back(CodeTab + "return cond;\n");
                trace.end(impl_field, serv);
                impl_field.push_back("}\n");

                if (is_arrayed) {
                    impl_field.push_back("template <uint32_t IDX>\n");
                }
                impl_field.push_back("bool " + mod_class_name + "::__cond_" + serv_entry.first + "(" + arglists + ") {\n");
                vulDebugAppendLines(impl_field, impl_field_debug, lowerPortIndexDims(lb_iter->second.cond_codelines, serv.port_dims, mod.connection_config), lb_iter->second.cond_codelines_debug);
                impl_field.push_back("}\n");

                if (is_arrayed) {
                    impl_field.push_back("template <uint32_t IDX>\n");
                }
                impl_field.push_back("void " + mod_class_name + "::__impl_" + serv_entry.first + "(" + arglists + ") {\n");
                vulDebugAppendLines(impl_field, impl_field_debug, lowerPortIndexDims(lb_iter->second.codelines, serv.port_dims, mod.connection_config), lb_iter->second.codelines_debug);
                impl_field.push_back("}\n");
            }
        }

        if (lb_iter == mod.serv_logic_blocks.end()) {
            if (is_arrayed) impl_field.push_back("template <uint32_t IDX>\n");
            impl_field.push_back(rettype + " " + mod_class_name + "::" + serv_entry.first + "(" + arglists + ") {\n");
            guard.emitCheck(impl_field);
            trace.begin(impl_field, serv);
            emitForwardService(ctx, serv);
            trace.end(impl_field, serv);
            impl_field.push_back("}\n");
        }
        decl_public_field.push_back("\n");
        impl_field.push_back("\n");
    }

    // generate query declarations
    for (const auto &query_entry : mod.queries) {
        const string &query_name = query_entry.first;
        const auto &query = query_entry.second;
        auto lb_iter = mod.query_logic_blocks.find(query_name);
        if (lb_iter == mod.query_logic_blocks.end()) {
            throw VulException("Missing logic block for query " + query_name);
        }

        decl_public_field.push_back(query.ret_type.toString() + " " + query_name + "() const;\n");
        impl_field.push_back(query.ret_type.toString() + " " + mod_class_name + "::" + query_name + "() const {\n");
        vulDebugAppendLines(impl_field, impl_field_debug, lowerPortIndexDims(lb_iter->second.codelines, {}, mod.connection_config), lb_iter->second.codelines_debug);
        impl_field.push_back("}\n");
        impl_field.push_back("\n");
    }

}

} // namespace detail

} // namespace simgen
