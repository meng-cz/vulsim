#include "pipeline_reader.hpp"
#include "declaration_args.hpp"
#include "errormsg.hpp"

namespace vulcpp {
using cppparse::MacroEntry;

std::vector<MacroEntry> readEndpoints(const MacroEntry &normalized) {
    const bool staged = normalized.name == "STAGED_PIPELINE";
    std::vector<MacroEntry> endpoints;
    for (size_t i = staged ? 1 : 3; i < normalized.args.size(); ++i) {
        auto pos = i < normalized.arg_pos.size() ? normalized.arg_pos[i] : normalized.pos;
        auto arg = cppparse::parseMacroFragment(normalized.args[i], pos);
        const auto kind = arg.name;
        if (kind != "IREG" && kind != "OREG" && kind != "OVALID") {
            if (staged) throw VulException("E_SP_POS: invalid endpoint " + kind);
            if (kind == "REQUEST") {
                if (arg.has_body) throw VulException("PIPELINE REQUEST does not accept a body");
                arg.name = "PIPELINE_REQUEST";
            } else if (kind != "IVALID") {
                throw VulException("PIPELINE only accepts IREG, OREG, IVALID, OVALID and REQUEST endpoints");
            }
        }
        auto &endpoint = endpoints.emplace_back(normalizeDeclaration(arg));
        if (staged && (endpoint.args.size() > 2 || (kind != "IREG" && endpoint.has_body)))
            throw VulException("E_SP_POS: " + kind + " prohibits ports and output reset blocks");
        if (kind != "IREG" && endpoint.has_body)
            throw VulException(kind + " does not accept a reset block");
    }
    return endpoints;
}

std::vector<MacroEntry> readStates(MacroEntry &stage) {
    std::vector<MacroEntry> states;
    try {
        states = cppparse::takeDeclarationPrefix(stage, "STATE");
    } catch (const VulException &e) {
        throw VulException("E_SP_POS: malformed STATE declaration: " + e.getError().msg);
    }
    for (auto &state : states) state = normalizeDeclaration(state);
    return states;
}

} // namespace vulcpp
