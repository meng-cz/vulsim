#include "reader.hpp"
#include "common.hpp"
#include "declaration_args.hpp"
#include "ir_fields.hpp"
#include "pipeline_reader.hpp"
#include "source_files.hpp"
#include "stringop.hpp"
#include "vulir/kinds.hpp"
#include "vulir/validate.hpp"
#include "vullib.hpp"

#include <regex>
#include <tuple>
#include <set>

namespace vulcpp {
using namespace vulir;
namespace {
using cppparse::MacroEntry;
using stringop::trim;

static void collectSimulationHeaders(
    vector<string> &headers, const string &file, const cppparse::TrimResult &input
) {
    const auto &lines = input.lines;
    static const std::regex directive(R"(^\s*#\s*([a-zA-Z_]+)\b)");
    static const std::regex quoted_header(R"inc(^\s*#\s*include\s*"([^"]+\.hpp)"\s*$)inc");
    std::set<string> seen;
    size_t conditional_depth = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto &line = lines[i];
        std::smatch match;
        if (!std::regex_search(line, match, directive)) continue;
        const string name = match[1];
        if (name == "if" || name == "ifdef" || name == "ifndef") {
            ++conditional_depth;
        } else if (name == "endif" && conditional_depth > 0) {
            --conditional_depth;
        } else if (name == "include" && std::regex_match(line, match, quoted_header)) {
            VulErrorContextGuard guard{"resolving component #include at " +
                file + ":" + std::to_string(input.mapping[i] + 1)};
            if (conditional_depth != 0)
                throw VulException("Component C++ header includes in .vul must be unconditional");
            auto output_header = match[1].str();
            if (seen.insert(output_header).second)
                headers.push_back(std::move(output_header));
        }
    }
}

static void collectIncludes(Unit &unit, const vector<string> &code_lines) {
    const string prefix = "#include";
    for (const auto &line_raw : code_lines) {
        string line = trim(line_raw);
        if (line.rfind(prefix, 0) != 0) {
            continue;
        }
        size_t first_quote = line.find_first_of("\"<", prefix.size());
        if (first_quote == string::npos) {
            continue;
        }
        const bool angled = line[first_quote] == '<';
        size_t second_quote = line.find(angled ? '>' : '"', first_quote + 1);
        if (second_quote == string::npos || second_quote <= first_quote + 1) {
            continue;
        }
        string included_path = trim(line.substr(first_quote + 1, second_quote - first_quote - 1));
        if (vulsource::isVulInclude(included_path)) {
            continue;
        }
        // Quoted C++ headers retain the existing behavior (not propagated).
        if (!angled) {
            continue;
        }
        bool escaped = false;
        // Also recognize the original unqualified runtime header names in Main files.
        for (auto s : VulLibFiles) {
            if (included_path == s || included_path == std::filesystem::path(s).filename()) {
                escaped = true;
                break;
            }
        }
        for (auto s : VulEscapedHeaders) {
            if (included_path == s) {
                escaped = true;
                break;
            }
        }
        if (escaped) {
            continue;
        }
        unit.includes.push_back(included_path);
    }

}

// Read nested scopes before binding. Only code fields retain block text.
struct Reader {
    Design &design;
    Unit &unit;
    SourceInfo &source;
    const cppparse::TrimResult &input;
    const vector<string> &original;
    std::size_t next_id = 0;

    Position position(cppparse::LinePosition pos) const {
        return {static_cast<int32_t>(input.mapping.at(pos.line)), pos.column};
    }

    string location(cppparse::LinePosition pos) const {
        auto original = position(pos);
        return source.file + " Line " + std::to_string(original.line + 1) + ":" + std::to_string(original.column + 1);
    }

    void record(const string &id, const MacroEntry &e) {
        auto start = position(e.pos);
        source.declarations.emplace(id, start);
        // Scanner columns count bytes. VULIR origins use UTF-16 code units.
        const auto &line = original.at(start.line);
        if (static_cast<size_t>(start.column) >= line.size()) return; // spliced line
        start.column = 0;
        for (int32_t i = 0; i < e.pos.column; ++i) {
            unsigned char c = line.at(i);
            if ((c & 0xc0) != 0x80) start.column += c >= 0xf0 ? 2 : 1;
        }
        auto end = start;
        end.column += e.name == "PIPELINE_REQUEST" ? 7 : e.name.size();
        design.document.origins[id].push_back({"text", source.file, start, end});
    }

    static void attributes(Node &node, const MacroEntry &e, const Kind &kind) {
        const auto &args = e.args;
        for (size_t i = 0; i < kind.prefix.size() && i < args.size(); ++i)
            if (!args[i].empty()) node.attrs.emplace(kind.prefix[i], args[i]);
        if (node.kind == "option_parameter") {
            node.items.assign(args.begin() + 2, args.end());
            return;
        }
        if (node.kind == "query") {
            if (args.size() == 3) node.debug = parseBoolAttribute("debug", args[2]);
            return;
        }
        if (node.kind == "pipeline" || node.kind == "staged_pipeline") return;
        for (size_t i = kind.prefix.size(); i < args.size(); ++i) {
            const auto &arg = args[i];
            if (arg.starts_with("ARG(") || arg.starts_with("RESP(")) break;
            auto attr = parseKeyValueArg(arg);
            if (!attr) throw VulException("Malformed " + e.name + " attribute: " + arg);
            auto &[key, value] = *attr;
            if (key.find('(') != string::npos) continue; // binding
            if (key == "handshake") node.handshake = parseBoolAttribute(key, value);
            else {
                if (key == "enq_alias" || key == "deq_alias") key.resize(3);
                if (!node.attrs.emplace(key, value).second)
                    throw VulException("Duplicate ASYNCQUEUE " + key + " alias");
            }
        }
    }

    Node read(MacroEntry e) {
        VulErrorContextGuard guard(e.name + " at " + location(e.pos));
        const auto &kind = bySpelling(e.name);
        Node node{string(kind.name), unit.id + "." + std::to_string(++next_id)};
        record(node.id, e);
        if (!connection(node.kind)) attributes(node, e, kind);
        readFields(node, e);
        if (node.kind == "rom") {
            auto &init = node.attrs.at("init");
            string slot = "asset." + node.id;
            const auto path = parsePathMacroArg(init);
            design.environment.assets.emplace(slot, path);
            if (!std::filesystem::path(path).has_parent_path()) design.environment.discover.emplace(slot, path);
            design.document.imports.push_back({"asset", slot});
            init = slot;
        }
        if (node.kind == "pipeline" || node.kind == "staged_pipeline")
            for (auto &endpoint : readEndpoints(e)) node.endpoints.push_back(read(std::move(endpoint)));
        if (group(node.kind)) {
            if (!e.has_body) throw VulException(e.name + " must use a code block");
            auto entries = cppparse::findAllMacroEntriesPreservingLinePositions(e.body, e.body_pos);
            for (auto &nested : entries)
                node.decls.push_back(read(normalizeDeclaration(nested, location(nested.pos))));
        } else if (node.kind == "stage" || (e.has_body && node.kind != "struct" && node.kind != "enum")) {
            if (!e.has_body) throw VulException("E_SP_POS: STAGE requires a body");
            if (node.kind == "stage")
                for (auto &state : readStates(e)) node.states.push_back(read(std::move(state)));
            Code code;
            for (size_t i = 0; i < e.body.size(); ++i) {
                if (i) code.text += '\n';
                code.text += e.body[i];
                source.code[node.id].push_back(position(e.body_pos.at(i)));
            }
            if (node.kind == "wire") node.init = std::move(code);
            else if (node.kind == "register" || node.kind == "ireg" || node.kind == "state")
                node.reset = std::move(code);
            else node.body = std::move(code);
        }
        return node;
    }

    void run(bool preview) {
        auto entries = preview ? cppparse::findPublicMacroEntries(input.lines) : cppparse::findAllMacroEntries(input.lines);
        std::set<string> seen;
        for (auto &entry : entries) {
            VulErrorContextGuard guard("Declaration at " + location(entry.pos));
            if (entry.name == "REQUEST_CALLER")
                throw VulException("REQUEST_CALLER has been retired; REQUEST calls are analyzed from the VULC++ simulation implementation");
            const bool harness = unit.kind == "harness";
            if (harness && entry.name == "OPTION_PARAMETER" && entry.args.size() == 2)
                entry.args.push_back(entry.args[1]);
            auto e = normalizeDeclaration(entry, location(entry.pos));
            if (e.name == "PROJECT" || (harness && e.name == "TOP")) {
                if (unit.kind == "header") throw VulException("PROJECT is only allowed in module implementation files");
                if (e.has_body) throw VulException(e.name + " must be a declaration without code block");
                if (!seen.insert(e.name).second) throw VulException("Multiple " + e.name + " declarations are not allowed");
                if (parsePathMacroArg(e.args.at(0)).empty()) throw VulException(e.name + " path cannot be empty");
                continue;
            }
            if (harness && (e.name == "PARAMETER" || e.name == "BOOL_PARAMETER" ||
                            e.name == "TYPE_PARAMETER" || e.name == "OPTION_PARAMETER")) {
                if (e.has_body || e.args.size() < 2)
                    throw VulException("E_ARG: " + e.name + " requires a name and value");
                if (!seen.insert("actual." + e.args[0]).second)
                    throw VulException("E_ARG: duplicate top argument: " + e.args[0]);
                const auto form = e.name == "PARAMETER" ? "int" : e.name == "BOOL_PARAMETER" ? "bool" :
                                  e.name == "TYPE_PARAMETER" ? "type" : "option";
                unit.actuals.push_back({e.args[0], form, e.args[1]});
                source.actuals.push_back(position(e.pos));
            } else unit.decls.push_back(read(std::move(e)));
        }
        resolveAsyncRefs(unit.decls);
    }
};
} // namespace

Unit &readUnit(Design &design, const string &name, const std::filesystem::path &path,
               FileRole role, bool model, size_t ordinal) {
    const bool header = role == FileRole::Header, harness = role == FileRole::Harness;
    vulsource::requireExtension(path, header ? vulsource::HeaderExtension :
        harness ? vulsource::TestExtension : vulsource::ModuleExtension,
        header ? "Global header" : harness ? "Test Main" : "Module");
    VulErrorContextGuard guard("reading from file '" + path.string() + "'");
    auto original = cppparse::readFileLines(path.string());
    auto input = cppparse::stripComments(original);
    auto &doc = design.document;
    auto &unit = doc.units.emplace_back();
    unit.kind = header ? "header" : harness ? "harness" :
                role == FileRole::Interface ? "component_interface" : "module";
    unit.id = "u" + std::to_string(ordinal ? ordinal : doc.units.size());
    if (!header && !harness && name.size() < 96) unit.id += "." + name;
    if (!header && !harness) unit.name = name;
    auto &source = design.environment.sources[unit.id];
    source.file = path.string();
    doc.origins[unit.id].push_back({"text", source.file, {}, {}});
    if (harness) collectIncludes(unit, input.lines);
    if (model) collectSimulationHeaders(design.environment.simulation_headers[unit.id], source.file, input);
    Reader{design, unit, source, input, original}.run(role == FileRole::Preview || role == FileRole::Interface);
    validateUnit(unit, role == FileRole::Implementation, &doc.origins);
    return unit;
}

} // namespace vulcpp

namespace vulcpp {
namespace {
struct ReloadItem {
    string id, parent, list, kind, name, file;
    vector<std::pair<string,string>> graph;
};
vector<ReloadItem> reloadItems(const Design &design) {
    vector<ReloadItem> result;
    auto add = [&](ReloadItem item) {
        auto it = design.document.origins.find(item.id);
        if (it!=design.document.origins.end()) {
            for (const auto &origin : it->second) {
                if (origin.kind=="graph" && !origin.object.empty()) item.graph.emplace_back(origin.uri,origin.object);
                if (origin.kind=="text" && item.file.empty()) item.file=origin.uri;
            }
        }
        result.push_back(std::move(item));
    };
    auto visit = [&](auto &&self,const vector<Node> &nodes,const string &parent,const string &list) -> void {
        for (const auto &n : nodes) {
            auto it=n.attrs.find("name");
            if (it==n.attrs.end()) it=n.attrs.find("alias");
            add({n.id,parent,list,n.kind,it==n.attrs.end() ? string{} : it->second});
            self(self,n.decls,n.id,"decls");
            self(self,n.states,n.id,"states");
            self(self,n.endpoints,n.id,"endpoints");
        }
    };
    for (const auto &u : design.document.units) {
        auto it=design.environment.sources.find(u.id);
        add({u.id,{},"units",u.kind,u.name,it==design.environment.sources.end() ? string{} : it->second.file});
        visit(visit,u.decls,u.id,"decls");
    }
    return result;
}
} // namespace

ReloadMatch matchReload(const Design &before,const Design &after) {
    auto old = reloadItems(before), current = reloadItems(after);
    // Graph object identities and structural identities occupy separate
    // namespaces. A conflicting graph origin must not fall back to an ordinal.
    using Key = std::tuple<string,string,string,string,string>;
    struct Index {
        std::map<std::pair<string,string>,vector<string>> objects;
        std::map<Key,vector<string>> declarations;
        std::set<string> conflicts;
    };
    auto key = [](const ReloadItem &item,const string &parent) -> Key {
        return {parent,item.list,item.kind,item.name,item.parent.empty() ? item.file : ""};
    };
    auto index = [&](const vector<ReloadItem> &items) {
        Index out;
        for (const auto &item : items) {
            if (item.graph.empty()) out.declarations[key(item,item.parent)].push_back(item.id);
            else {
                for (const auto &origin : item.graph) out.objects[origin].push_back(item.id);
                if (item.graph.size()>1) out.conflicts.insert(item.id);
            }
        }
        return out;
    };
    auto from=index(old), to=index(current);
    ReloadMatch result;
    for (const auto &item : old) {
        auto match = [&](const auto &prior,const auto &candidates) {
            if (prior.size()!=1 || from.conflicts.contains(item.id) || candidates.size()>1 ||
                (!candidates.empty() && to.conflicts.contains(candidates.front())))
                result.ambiguous.push_back(item.id);
            else if (candidates.empty()) result.invalidated.push_back(item.id);
            else result.matched.emplace(item.id,candidates.front());
        };
        if (!item.graph.empty()) {
            const auto &origin=item.graph.front();
            match(from.objects.at(origin),to.objects[origin]);
            continue;
        }
        if (item.parent.empty() ? item.file.empty() :
            (item.name.empty() || !result.matched.contains(item.parent))) {
            result.invalidated.push_back(item.id);
            continue;
        }
        const auto parent=item.parent.empty() ? string{} : result.matched.at(item.parent);
        match(from.declarations.at(key(item,item.parent)),to.declarations[key(item,parent)]);
    }
    return result;
}
} // namespace vulcpp
