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

#include "apiinline/register.hpp"
#include "module/instance.hpp"

#include "apiinline/render.hpp"

#include <sstream>
#include <unordered_map>

namespace apiinline {

namespace {

struct RegisterInfo {
    const VulStaticRegister *reg = nullptr;
    uint32_t width = 0;
    vector<FlatField> fields;
    string type_str;
    string helper_name;
    string rdata_port;
    string wen_port;
    string wdata_port;
    string holdnext_port;
    string resetnext_port;
    string default_expr;
    bool uses_hold = false;
    bool uses_reset = false;
};

string readRegisterExpr(const RegisterInfo &info, const string &rdata_expr) {
    if (pipelineInput(info.reg->role)) throw VulException("Pipeline input is write-only outside PIPELINE: " + info.reg->name);
    if (info.reg->dims.empty()) {
        return info.helper_name + "()";
    }
    const string prefix = info.rdata_port + "[";
    if (rdata_expr.rfind(prefix, 0) == 0 && rdata_expr.back() == ']') {
        return info.helper_name + "(" +
               rdata_expr.substr(prefix.size(), rdata_expr.size() - prefix.size() - 1) + ")";
    }
    return info.helper_name + "(" + rdata_expr + ")";
}

string readRegisterHelper(const RegisterInfo &info) {
    std::ostringstream os;
    const string rdata_arg = "__vul_rdata";
    os << info.type_str << " " << info.helper_name << "(";
    if (!info.reg->dims.empty()) {
        os << "uint32_t idx";
    }
    os << ") {\n";
    os << "  const Int<" << info.width << "> &" << rdata_arg << " = "
       << info.rdata_port;
    if (!info.reg->dims.empty()) {
        os << "[idx]";
    }
    os << ";\n";
    if (info.fields.size() == 1 && info.fields[0].name == "value") {
        os << "  " << info.type_str << " value = " << info.default_expr << ";\n";
    } else {
        os << "  " << info.type_str << " value = " << info.default_expr << ";\n";
    }
    for (const auto &field : info.fields) {
        const string extracted = uintExtractExpr(rdata_arg, field.offset + field.width - 1, field.offset);
        os << "  " << field.name << " = "
           << unpackFlatFieldValueExpr(field.name, extracted, field) << ";\n";
    }
    os << "  return value;\n";
    os << "}\n";
    return os.str();
}

string registerWriteHelper(const RegisterInfo &info) {
    const bool is_array = !info.reg->dims.empty();
    std::ostringstream os;
    os << "template <uint32_t P = 0>\n";
    os << "void __vul_reg_setnext_" << info.reg->name << "(";
    if (is_array) {
        os << "uint32_t __vul_reg_idx, ";
    }
    os << info.type_str << " value) {\n";
    os << "  Int<" << info.width << "> __vul_reg_wdata = 0;\n";
    for (const auto &field : info.fields) {
        const string value = packFlatFieldValueExpr(
            flatFieldValueExpr("value", field.name), field);
        os << "  " << uintExtractExpr("__vul_reg_wdata", field.offset + field.width - 1, field.offset)
           << " = " << value << ";\n";
    }
    const string idx = is_array ? "[__vul_reg_idx]" : "";
    const string port = info.reg->ports > 1 ? "[P]" : "";
    os << "  " << info.wdata_port << idx << port << " = __vul_reg_wdata;\n";
    os << "  " << info.wen_port << idx << port << " = true;\n";
    os << "}\n";
    return os.str();
}

string registerControlHelpers(const RegisterInfo &info) {
    std::ostringstream os;
    const bool is_array = !info.reg->dims.empty();
    for (const auto &method : {"holdnext", "resetnext"}) {
        if ((method == string("holdnext") && !info.uses_hold) ||
            (method == string("resetnext") && !info.uses_reset)) continue;
        const string port = method == string("holdnext")
            ? info.holdnext_port : info.resetnext_port;
        const string helper = "__vul_reg_" + string(method) + "_" + info.reg->name;
        if (is_array) {
            os << "void " << helper << "(uint32_t __vul_reg_idx) {\n";
            os << "  " << port << "[__vul_reg_idx] = true;\n";
            os << "}\n";
        }
        os << "void " << helper << "() {\n";
        if (is_array) {
            os << "  for (uint32_t __vul_i = 0; __vul_i < " << info.reg->dims[0]
               << "; ++__vul_i) {\n";
            os << "    " << port << "[__vul_i] = true;\n";
            os << "  }\n";
        } else {
            os << "  " << port << " = true;\n";
        }
        os << "}\n";
    }
    return os.str();
}

string controlRegisterBlock(
    const RegisterInfo &info,
    const string &method_name,
    const string &idx_expr
) {
    const bool is_array = (!info.reg->dims.empty());
    const string &port = (method_name == "holdnext") ? info.holdnext_port : info.resetnext_port;
    std::ostringstream os;
    os << "{\n";
    if (is_array && idx_expr.empty()) {
        os << "  for (uint32_t __vul_i = 0; __vul_i < " << info.reg->dims[0] << "; ++__vul_i) {\n";
        os << "    " << port << "[__vul_i] = true;\n";
        os << "  }\n";
    } else if (is_array) {
        os << "  " << port << "[" << idx_expr << "] = true;\n";
    } else {
        os << "  " << port << " = true;\n";
    }
    os << "}";
    return os.str();
}

string writeRegisterBlock(
    const RegisterInfo &info,
    const string &idx_expr,
    const string &port_expr,
    const string &value_expr
) {
    const bool is_ported = (info.reg->ports > 1);
    const bool is_array = (!info.reg->dims.empty());
    std::ostringstream os;
    os << "{\n";
    os << "  " << info.type_str << " __vul_reg_value = (" << value_expr << ");\n";
    os << "  Int<" << info.width << "> __vul_reg_wdata = 0;\n";
    for (const auto &field : info.fields) {
        const string value = packFlatFieldValueExpr(flatFieldValueExpr("__vul_reg_value", field.name), field);
        os << "  " << uintExtractExpr("__vul_reg_wdata", field.offset + field.width - 1, field.offset)
           << " = " << value << ";\n";
    }
    if (is_array && is_ported) {
        os << "  " << info.wdata_port << "[" << idx_expr << "][" << port_expr << "] = __vul_reg_wdata;\n";
        os << "  " << info.wen_port << "[" << idx_expr << "][" << port_expr << "] = true;\n";
    } else if (is_array) {
        os << "  " << info.wdata_port << "[" << idx_expr << "] = __vul_reg_wdata;\n";
        os << "  " << info.wen_port << "[" << idx_expr << "] = true;\n";
    } else if (is_ported) {
        os << "  " << info.wdata_port << "[" << port_expr << "] = __vul_reg_wdata;\n";
        os << "  " << info.wen_port << "[" << port_expr << "] = true;\n";
    } else {
        os << "  " << info.wdata_port << " = __vul_reg_wdata;\n";
        os << "  " << info.wen_port << " = true;\n";
    }
    os << "}";
    return os.str();
}

string inlineRegisterReadsInExpr(
    const string &code,
    TokenRange tokens,
    const unordered_map<string, RegisterInfo> &registers
) {
    if (tokens.empty()) return {};
    vector<Replacement> repls;
    for (int i = 0; i < static_cast<int>(tokens.size()); ++i) {
        auto reg_it = registers.find(tokens[i].spelling);
        if (reg_it == registers.end() || tokens[i].kind != CXToken_Identifier) {
            continue;
        }
        const RegisterInfo &info = reg_it->second;
        if (pipelineOutput(info.reg->role)) {
            int end = i + 1;
            while (end < static_cast<int>(tokens.size())) {
                if (tokens[end].spelling == "[") {
                    int close = findMatching(tokens, end, "[", "]");
                    if (close < 0) break;
                    end = close + 1;
                } else if (tokens[end].spelling == "." && end + 1 < static_cast<int>(tokens.size())) {
                    end += 2;
                    if (end < static_cast<int>(tokens.size()) && tokens[end].spelling == "<") {
                        int close = findMatching(tokens, end, "<", ">");
                        if (close < 0) break;
                        end = close + 1;
                    }
                    if (end < static_cast<int>(tokens.size()) && tokens[end].spelling == "(") {
                        int close = findMatching(tokens, end, "(", ")");
                        if (close < 0) break;
                        end = close + 1;
                    }
                } else break;
            }
            const string op = end < static_cast<int>(tokens.size()) ? tokens[end].spelling : "";
            if (op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" || op == "&=" || op == "|=" || op == "^=" || op == "<<=" || op == ">>=" || op == "++" || op == "--" || (i > 0 && (tokens[i-1].spelling == "++" || tokens[i-1].spelling == "--")))
                throw VulException("Pipeline output is read-only outside PIPELINE: " + info.reg->name);
        }

        if (i + 2 < static_cast<int>(tokens.size()) && tokens[i + 1].spelling == "." && tokens[i + 2].spelling == "get") {
            int open_idx = i + 3;
            if (open_idx < static_cast<int>(tokens.size()) && tokens[open_idx].spelling == "(") {
                int close_idx = findMatching(tokens, open_idx, "(", ")");
                if (close_idx >= 0 && !overlapsExisting(repls, tokens[i].start, tokens[close_idx].end)) {
                    repls.push_back(Replacement{
                        tokens[i].start,
                        tokens[close_idx].end,
                        readRegisterExpr(info, info.rdata_port)
                    });
                }
            }
            continue;
        }

        if (!info.reg->dims.empty() && i + 1 < static_cast<int>(tokens.size()) && tokens[i + 1].spelling == "[") {
            int close_idx = findMatching(tokens, i + 1, "[", "]");
            if (close_idx >= 0 && i + 2 <= close_idx - 1 && !overlapsExisting(repls, tokens[i].start, tokens[close_idx].end)) {
                const auto indices = tokens.subspan(i + 2, close_idx - i - 2);
                string idx_expr = inlineRegisterReadsInExpr(code, indices, registers);
                repls.push_back(Replacement{
                    tokens[i].start,
                    tokens[close_idx].end,
                    readRegisterExpr(info, info.rdata_port + "[" + idx_expr + "]")
                });
            }
            continue;
        }

        bool is_member_receiver = (i + 1 < static_cast<int>(tokens.size()) && tokens[i + 1].spelling == ".");
        bool is_member_name = (i > 0 && tokens[i - 1].spelling == ".");
        if (!is_member_receiver && !is_member_name && !overlapsExisting(repls, tokens[i].start, tokens[i].end)) {
            repls.push_back(Replacement{
                tokens[i].start,
                tokens[i].end,
                readRegisterExpr(info, info.rdata_port)
            });
        }
    }
    // Keep source offsets absolute while checking overlaps, then rebase only
    // the edits on this argument. Nested indices share the parent's tokens.
    for (auto &edit : repls) {
        edit.start -= tokens.front().start;
        edit.end -= tokens.front().start;
    }
    return applyReplacements(sourceBetween(code, tokens.front(), tokens.back()), std::move(repls));
}

} // namespace

InlineCode inlineRegisterAPIs(
    const VulStaticModuleInstance &module,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &logic_hls_codes,
    const VulDebugLocs &logic_hls_debug,
    InlineTokenCache *cache
) {
    unordered_map<string, RegisterInfo> registers;
    for (const auto &reg : module.registers) {
        RegisterInfo info;
        info.reg = &reg;
        info.type_str = reg.signature.toString();
        info.helper_name = "__vul_read_reg_" + reg.name;
        info.rdata_port = "rdata_" + reg.name + "__";
        info.wen_port = "wen_" + reg.name + "__";
        info.wdata_port = "wdata_" + reg.name + "__";
        info.holdnext_port = "holdnext_" + reg.name + "__";
        info.resetnext_port = "resetnext_" + reg.name + "__";
        flatten_type_signature(reg.signature, bundlelib, "value", info.width, info.fields);
        if (info.fields.size() == 1 && info.fields[0].name == "value" &&
            enumDefaultValueExpr(reg.signature, bundlelib).empty()) {
            info.default_expr = "0";
        } else {
            info.default_expr = defaultValueExprForType(reg.signature, bundlelib);
        }
        registers[reg.name] = std::move(info);
    }
    if (registers.empty()) {
        return {logic_hls_codes, logic_hls_debug};
    }

    InlineTokenCache local;
    const auto &[code, tokens] = (cache ? *cache : local).get(logic_hls_codes);
    if (tokens.empty()) {
        return {logic_hls_codes, logic_hls_debug};
    }
    // Match the framework's conditional hold/reset ports: unused controls
    // must not leave helper definitions referring to undeclared signals.
    for (std::size_t i = 0; i + 2 < tokens.size(); ++i) {
        auto found = registers.find(tokens[i].spelling);
        if (found == registers.end() || tokens[i].spelling.empty() ||
            tokens[i + 1].spelling != ".") continue;
        if (tokens[i + 2].spelling == "holdnext") found->second.uses_hold = true;
        if (tokens[i + 2].spelling == "resetnext") found->second.uses_reset = true;
    }
    vector<Replacement> repls;
    const size_t logic_func_pos = findLogicSubmoduleFunctionStart(code);
    for (const auto &entry : registers) {
        string helper_defs;
        if (!pipelineInput(entry.second.reg->role)) helper_defs += readRegisterHelper(entry.second);
        if (!pipelineOutput(entry.second.reg->role)) helper_defs += registerWriteHelper(entry.second);
        if (entry.second.reg->role == VulRegisterRole::Ordinary) helper_defs += registerControlHelpers(entry.second);
        helper_defs += "\n";
        if (logic_func_pos != string::npos)
            repls.push_back({uint32_t(logic_func_pos), uint32_t(logic_func_pos),
                             std::move(helper_defs), module.declaration(entry.first)});
    }
    for (int i = 0; i < static_cast<int>(tokens.size()); ++i) {
        if (logic_func_pos != string::npos && tokens[i].start < logic_func_pos) {
            continue;
        }
        auto reg_it = registers.find(tokens[i].spelling);
        if (reg_it == registers.end() || tokens[i].kind != CXToken_Identifier) {
            continue;
        }
        const RegisterInfo &info = reg_it->second;
        if (pipelineOutput(info.reg->role)) {
            int end = i + 1;
            while (end < static_cast<int>(tokens.size())) {
                if (tokens[end].spelling == "[") {
                    int close = findMatching(tokens, end, "[", "]");
                    if (close < 0) break;
                    end = close + 1;
                } else if (tokens[end].spelling == "." && end + 1 < static_cast<int>(tokens.size())) {
                    end += 2;
                    if (end < static_cast<int>(tokens.size()) && tokens[end].spelling == "<") {
                        int close = findMatching(tokens, end, "<", ">");
                        if (close < 0) break;
                        end = close + 1;
                    }
                    if (end < static_cast<int>(tokens.size()) && tokens[end].spelling == "(") {
                        int close = findMatching(tokens, end, "(", ")");
                        if (close < 0) break;
                        end = close + 1;
                    }
                } else break;
            }
            const string op = end < static_cast<int>(tokens.size()) ? tokens[end].spelling : "";
            if (op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" || op == "&=" || op == "|=" || op == "^=" || op == "<<=" || op == ">>=" || op == "++" || op == "--" || (i > 0 && (tokens[i-1].spelling == "++" || tokens[i-1].spelling == "--")))
                throw VulException("Pipeline output is read-only outside PIPELINE: " + info.reg->name);
        }

        if (i + 2 < static_cast<int>(tokens.size()) && tokens[i + 1].spelling == "." && tokens[i + 2].spelling == "get") {
            int open_idx = i + 3;
            if (open_idx < static_cast<int>(tokens.size()) && tokens[open_idx].spelling == "(") {
                int close_idx = findMatching(tokens, open_idx, "(", ")");
                if (close_idx >= 0 && !overlapsExisting(repls, tokens[i].start, tokens[close_idx].end)) {
                    repls.push_back(Replacement{
                        tokens[i].start,
                        tokens[close_idx].end,
                        readRegisterExpr(info, info.rdata_port)
                    });
                }
            }
            continue;
        }

        int method_idx = -1;
        int cursor = i + 1;
        if (cursor < static_cast<int>(tokens.size()) && tokens[cursor].spelling == ".") {
            ++cursor;
            if (cursor < static_cast<int>(tokens.size()) && tokens[cursor].spelling == "template") {
                ++cursor;
            }
            if (cursor < static_cast<int>(tokens.size()) &&
                (tokens[cursor].spelling == "setnext" ||
                 tokens[cursor].spelling == "holdnext" ||
                 tokens[cursor].spelling == "resetnext")) {
                method_idx = cursor;
            }
        }
        if (method_idx >= 0) {
            const string method_name = tokens[method_idx].spelling;
            if (pipelineOutput(info.reg->role) || (info.reg->role != VulRegisterRole::Ordinary && method_name != "setnext"))
                throw VulException("Forbidden pipeline register operation: " + info.reg->name + "." + method_name);
            string port_expr = "0";
            int open_idx = method_idx + 1;
            if (method_name == "setnext" && open_idx < static_cast<int>(tokens.size()) && tokens[open_idx].spelling == "<") {
                int close_angle = findMatching(tokens, open_idx, "<", ">");
                if (close_angle >= 0) {
                    if (open_idx + 1 <= close_angle - 1) {
                        port_expr = sourceBetween(code, tokens[open_idx + 1], tokens[close_angle - 1]);
                    }
                    open_idx = close_angle + 1;
                }
            }
            if (open_idx < static_cast<int>(tokens.size()) && tokens[open_idx].spelling == "(") {
                int close_idx = findMatching(tokens, open_idx, "(", ")");
                if (close_idx >= 0) {
                    const auto args = splitTopLevelArgRanges(tokens, open_idx + 1, close_idx - 1);
                    const bool is_array = !info.reg->dims.empty();
                    if (method_name == "holdnext" || method_name == "resetnext") {
                        string idx_expr;
                        if (is_array && args.size() == 1) {
                            idx_expr = inlineRegisterReadsInExpr(code, args[0], registers);
                        } else if (!args.empty()) {
                            continue;
                        }
                        if (!overlapsExisting(repls, tokens[i].start, tokens[close_idx].end)) {
                            string call = "__vul_reg_" + method_name + "_" + info.reg->name + "(";
                            if (!idx_expr.empty()) {
                                call += idx_expr;
                            }
                            call += ")";
                            repls.push_back(Replacement{
                                tokens[i].start,
                                tokens[close_idx].end,
                                call
                            });
                        }
                        continue;
                    }
                    string idx_expr;
                    string value_expr;
                    if (is_array && args.size() >= 2) {
                        idx_expr = inlineRegisterReadsInExpr(code, args[0], registers);
                        value_expr = inlineRegisterReadsInExpr(code, args[1], registers);
                    } else if (!is_array && args.size() >= 1) {
                        value_expr = inlineRegisterReadsInExpr(code, args[0], registers);
                    } else {
                        continue;
                    }
                    if (!overlapsExisting(repls, tokens[i].start, tokens[close_idx].end)) {
                        string call = "__vul_reg_setnext_" + info.reg->name;
                        call += "<" + port_expr + ">";
                        call += "(";
                        if (is_array) {
                            call += idx_expr + ", ";
                        }
                        call += value_expr + ")";
                        repls.push_back(Replacement{
                            tokens[i].start,
                            tokens[close_idx].end,
                            call
                        });
                    }
                }
            }
            continue;
        }

        if (!info.reg->dims.empty() && i + 1 < static_cast<int>(tokens.size()) && tokens[i + 1].spelling == "[") {
            int close_idx = findMatching(tokens, i + 1, "[", "]");
            if (close_idx >= 0 && i + 2 <= close_idx - 1 && !overlapsExisting(repls, tokens[i].start, tokens[close_idx].end)) {
                // Replacing the outer read claims the entire subscript range.
                // Lower nested register reads before that range is hidden.
                const auto indices = TokenRange(tokens).subspan(i + 2, close_idx - i - 2);
                const string idx_expr = inlineRegisterReadsInExpr(code, indices, registers);
                repls.push_back(Replacement{
                    tokens[i].start,
                    tokens[close_idx].end,
                    readRegisterExpr(info, info.rdata_port + "[" + idx_expr + "]")
                });
            }
            continue;
        }

        bool is_member_receiver = (i + 1 < static_cast<int>(tokens.size()) && tokens[i + 1].spelling == ".");
        bool is_member_name = (i > 0 && tokens[i - 1].spelling == ".");
        if (!is_member_receiver && !is_member_name && !overlapsExisting(repls, tokens[i].start, tokens[i].end)) {
            repls.push_back(Replacement{
                tokens[i].start,
                tokens[i].end,
                readRegisterExpr(info, info.rdata_port)
            });
        }
    }

    return applyReplacementsWithDebug(logic_hls_codes, logic_hls_debug, std::move(repls));
}

vector<string> inlineRegisterAPIs(
    const VulStaticModuleInstance &module,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &logic_hls_codes
) {
    return inlineRegisterAPIs(module, bundlelib, logic_hls_codes, {}).lines;
}

} // namespace apiinline
