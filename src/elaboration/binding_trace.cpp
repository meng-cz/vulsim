#include "session.hpp"

namespace vulcomponent {
namespace {
Json recordJson(const VulBindingRecord &record, const std::map<string,string> &files) {
    auto file = files.find(record.file);
    Json result = {{"origin",record.origin}, {"expression",record.expression},
                   {"location",{{"file",file == files.end() ? record.file : file->second},
                                {"line",record.line},{"column",record.column}}},
                   {"dependencies",Json::object()}};
    if (!record.alias.empty()) result["alias"] = record.alias;
    if (record.coordinate_axis >= 0) result["coordinate_axis"] = record.coordinate_axis;
    if (record.replaces) result["replaces"] = recordJson(*record.replaces,files);
    for (const auto &[id,value] : record.dependencies)
        std::visit([&](const auto &item) { result["dependencies"][id] = item; },value);
    return result;
}
} // namespace

// Attach a caller's actual expressions only when rendering its physical
// instance. Cached declarations and generator inputs never contain this JSON.
Json BuildSession::bindingTrace(const Json &spec, const VulBindings &declarations, const VulArguments &args) const {
    Json result = Json::object();
    auto add = [&](const string &kind, const Json &group) {
        for (const auto &[id,value] : group.items()) {
            const auto *decl = declarations.trace && declarations.trace->contains(id)
                ? &declarations.trace->at(id) : nullptr;
            const auto *actual = args.trace && args.trace->contains(id) ? &args.trace->at(id) : nullptr;
            if (!decl && !actual) continue;
            auto &row = result[id];
            row = recordJson(actual ? *actual : *decl,trace_files);
            if (actual && decl) row["declaration"] = recordJson(*decl,trace_files);
            row["kind"] = kind;
            row["value"] = value.is_object() ? value.at("name") : value;
            if (value.is_object()) row["width"] = value.at("width");
        }
    };
    add("parameter",spec.at("parameters"));
    add("type",spec.at("types"));
    add("option",spec.at("options"));
    add("derived",spec.at("derived"));
    add("export_type",spec.at("exports").at("types"));
    add("export_value",spec.at("exports").at("values"));
    return result;
}
} // namespace vulcomponent
