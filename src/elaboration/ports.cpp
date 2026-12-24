#include "ports.hpp"
#include "vulir/arguments.hpp"
#include "stringop.hpp"

using stringop::trim;

namespace {
void setUniqueStringAttr(
    std::optional<string> &target,
    const string &macro_name,
    const string &key,
    const string &value
) {
    ensureAttrValue(macro_name, key, value);
    if (target.has_value()) {
        throw VulException(macro_name + " attribute '" + key + "' is specified more than once");
    }
    target = trim(value);
}

bool parseReqServAttribute(
    VulBoundPort &reqserv,
    ReqServParseOptions &options,
    const string &macro_name,
    const string &raw_arg
) {
    auto attr = parseKeyValueArg(raw_arg);
    if (!attr) return false;
    const string &key = attr->first;
    const string &value = attr->second;

    if (key == "dims") {
        if (!options.allow_dims) throw VulException(macro_name + " does not support dims");
        appendDimList(reqserv.port_dims, value);
        return true;
    }
    if (key == "handshake") {
        if (!options.allow_handshake) {
            throw VulException(macro_name + " does not support attribute 'handshake'");
        }
        if (options.handshake.has_value()) {
            throw VulException(macro_name + " attribute 'handshake' is specified more than once");
        }
        options.handshake = parseBoolAttribute(key, value);
        return true;
    }
    if (key == "ready") {
        if (!options.allow_ready) {
            throw VulException(macro_name + " does not support attribute 'ready'");
        }
        setUniqueStringAttr(options.ready, macro_name, key, value);
        return true;
    }
    if (key == "priority") {
        if (!options.allow_priority) {
            throw VulException(macro_name + " does not support attribute 'priority'");
        }
        setUniqueStringAttr(options.priority, macro_name, key, value);
        return true;
    }

    throw VulException(macro_name + " has unknown attribute '" + key + "'");
}

} // namespace

void bindSignature(const vulir::Declaration &entry, VulBoundPort &port, ReqServParseOptions &options) {
    for (size_t i = 1; i < entry.args.size(); ++i)
        if (!parseReqServAttribute(port, options, entry.name, entry.args[i]))
            throw VulException("Malformed " + entry.name + " attribute " + entry.args[i]);
    port.fields = entry.fields;
}
