#include "pipeline_config.hpp"

#include <json/json.hpp>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Json = nlohmann::json;
using Rule = rtlzz::PipelineDelay;
using Key = rtlzz::PipelineOperation;

Json parseProfile(const std::string& text) {
    // The default JSON object parser silently replaces repeated operation names.
    std::vector<std::set<std::string>> keys;
    return Json::parse(text, [&](int, Json::parse_event_t event, Json& value) {
        using Event = Json::parse_event_t;
        if (event == Event::object_start) {
            if (keys.size() == 3) throw std::runtime_error("unexpected nested object in delay rule");
            keys.emplace_back();
        } else if (event == Event::object_end) {
            keys.pop_back();
        } else if (event == Event::key) {
            const auto& name = value.get_ref<const std::string&>();
            if (!keys.back().insert(name).second)
                throw std::runtime_error("duplicate key '" + name + "'");
        } else if (event == Event::array_start) {
            throw std::runtime_error("arrays are not allowed in delay profiles");
        }
        return true;
    });
}

double number(const Json& value, const std::string& field) {
    if (!value.is_number() || !std::isfinite(value.get<double>()) || value.get<double>() < 0)
        throw std::runtime_error(field + " must be a finite non-negative number");
    return value.get<double>();
}

Rule coefficients(const Json& object, const std::string& name) {
    static const std::map<std::string, double Rule::*> fields = {
        {"base", &Rule::base}, {"minimum", &Rule::minimum},
        {"per_bit", &Rule::per_bit}, {"per_level", &Rule::per_level},
        {"per_input", &Rule::per_input}, {"per_select_level", &Rule::per_select_level},
        {"per_root_product", &Rule::per_root_product}, {"per_compressor_level", &Rule::per_compressor_level},
        {"per_fanout_level", &Rule::per_fanout_level}
    };
    if (!object.is_object()) throw std::runtime_error(name + " must be a delay rule object");
    Rule rule;
    for (const auto& [key, value] : object.items()) {
        auto it = fields.find(key);
        if (it == fields.end()) throw std::runtime_error(name + ": unknown delay coefficient '" + key + "'");
        rule.*(it->second) = number(value, name + "." + key);
    }
    return rule;
}

void parse(const Json& root, PipelineTimingConfig& config) {
    if (!root.is_object()) throw std::runtime_error("expected a JSON object");
    const auto version = root.find("version");
    if (version == root.end() || !version->is_number_integer() || *version != 1)
        throw std::runtime_error("expected version 1");
    for (const auto& [key, value] : root.items()) {
        if (key == "timing_relaxation_ratio") config.relaxation = number(value, key);
        else if (key != "version" && key != "default" && key != "operations")
            throw std::runtime_error("unknown field '" + key + "'");
    }

    std::map<std::string, Key> keys;
    for (int i = 0; i <= static_cast<int>(Key::Call); ++i) {
        auto key = static_cast<Key>(i);
        keys.emplace(rtlzz::pipelineOperationName(key), key);
    }
    if (auto ops = root.find("operations"); ops != root.end()) {
        if (!ops->is_object()) throw std::runtime_error("operations must be an object");
        for (const auto& [name, rule] : ops->items()) {
            auto key = keys.find(name);
            if (key == keys.end()) throw std::runtime_error("unknown operation '" + name + "'");
            config.delays.emplace(key->second, coefficients(rule, name));
        }
    }
    const bool hasDefault = root.contains("default");
    const Rule fallback = hasDefault ? coefficients(root.at("default"), "default") : Rule{};
    for (const auto& [name, key] : keys) {
        if (!hasDefault && !config.delays.contains(key))
            throw std::runtime_error("missing rule for " + name + " or default");
        config.delays.try_emplace(key, fallback);
    }
}
} // namespace

PipelineTimingConfig loadPipelineConfig(const std::filesystem::path& path) {
    try {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) throw std::runtime_error("cannot open file (use -d/--config-dir)");
        const auto length = file.tellg();
        if (length <= 0 || length > 1024*1024) throw std::runtime_error("expected a nonempty JSON file up to 1 MiB");
        std::string text(static_cast<std::size_t>(length), '\0');
        if (!file.seekg(0).read(text.data(), length)) throw std::runtime_error("cannot read file");
        PipelineTimingConfig config;
        config.source = path;
        parse(parseProfile(text), config);
        return config;
    } catch (const std::exception& e) {
        throw std::runtime_error(path.string() + ": " + e.what());
    }
}
