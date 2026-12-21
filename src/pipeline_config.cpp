#include "pipeline_config.hpp"

#include <libxml/parser.h>
#include <charconv>
#include <cmath>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace {
using Rule = rtlzz::PipelineDelay;
using Key = rtlzz::PipelineOperation;
using Attributes = std::map<std::string, std::string>;

[[noreturn]] void fail(const xmlNode* node, const std::string& reason) {
    throw std::runtime_error("line " + std::to_string(xmlGetLineNo(node)) + ": " + reason);
}

std::string nameOf(const xmlChar* name) {
    return reinterpret_cast<const char*>(name);
}

Attributes attributes(const xmlNode* node) {
    if (node->ns || node->nsDef) fail(node, "XML namespaces are not supported");
    Attributes result;
    for (auto attr = node->properties; attr; attr = attr->next) {
        const auto name = nameOf(attr->name);
        if (attr->ns) fail(node, "unexpected namespace on " + name);
        std::unique_ptr<xmlChar, xmlFreeFunc> text(xmlNodeListGetString(node->doc, attr->children, 1), xmlFree);
        result.emplace(name, text ? nameOf(text.get()) : "");
    }
    return result;
}

double number(const xmlNode* node, const std::string& key, const std::string& text) {
    double value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) || value < 0)
        fail(node, key + " must be a finite non-negative number, got '" + text + "'");
    return value;
}

Rule coefficients(const xmlNode* node, const Attributes& attrs) {
    static const std::map<std::string, double Rule::*> fields = {
        {"base", &Rule::base}, {"minimum", &Rule::minimum},
        {"per_bit", &Rule::per_bit}, {"per_level", &Rule::per_level},
        {"per_input", &Rule::per_input}, {"per_select_level", &Rule::per_select_level},
        {"per_root_product", &Rule::per_root_product}, {"per_compressor_level", &Rule::per_compressor_level},
        {"per_fanout_level", &Rule::per_fanout_level}
    };
    Rule rule;
    for (const auto& [key, text] : attrs) {
        auto it = fields.find(key);
        if (it == fields.end()) fail(node, "unknown delay coefficient '" + key + "'");
        rule.*(it->second) = number(node, key, text);
    }
    return rule;
}

bool ignored(const xmlNode* node) {
    return node->type == XML_COMMENT_NODE || xmlIsBlankNode(node);
}

void parse(xmlDoc* doc, PipelineTimingConfig& config) {
    if (doc->intSubset || doc->extSubset) throw std::runtime_error("DOCTYPE is not allowed");
    const auto root = xmlDocGetRootElement(doc);
    if (!root || nameOf(root->name) != "pipeline-delays")
        throw std::runtime_error("expected <pipeline-delays> root");
    auto header = attributes(root);
    if (header["version"] != "1") fail(root, "expected version=\"1\"");
    for (const auto& [key, text] : header) {
        if (key == "timing_relaxation_ratio") config.relaxation = number(root,key,text);
        else if (key != "version") fail(root, "unknown attribute '" + key + "'");
    }

    std::map<std::string, Key> keys;
    for (int i = 0; i <= static_cast<int>(Key::Call); ++i) {
        auto key = static_cast<Key>(i);
        keys.emplace(rtlzz::pipelineOperationName(key), key);
    }
    Rule fallback;
    bool hasDefault = false;
    for (auto node = root->children; node; node = node->next) {
        if (ignored(node)) continue;
        if (node->type != XML_ELEMENT_NODE) fail(node, "expected a delay rule");
        for (auto child = node->children; child; child = child->next)
            if (!ignored(child)) fail(child, "delay rules cannot have nested content");
        auto attrs = attributes(node);
        const auto tag = nameOf(node->name);
        if (tag == "default") {
            if (hasDefault) fail(node, "duplicate default rule");
            fallback = coefficients(node, attrs);
            hasDefault = true;
        } else if (tag == "operation") {
            auto name = attrs.extract("name");
            if (name.empty()) fail(node, "missing operation name");
            auto key = keys.find(name.mapped());
            if (key == keys.end()) fail(node, "unknown operation '" + name.mapped() + "'");
            if (!config.delays.emplace(key->second, coefficients(node, attrs)).second)
                fail(node, "duplicate operation '" + name.mapped() + "'");
        } else fail(node, "unexpected element <" + tag + ">");
    }
    for (const auto& [name, key] : keys) {
        if (!hasDefault && !config.delays.contains(key)) fail(root, "missing rule for " + name + " or <default>");
        config.delays.try_emplace(key, fallback);
    }
}
} // namespace

PipelineTimingConfig loadPipelineConfig(const std::filesystem::path& path) {
    try {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) throw std::runtime_error("cannot open file (use -d/--config-dir)");
        const auto length = file.tellg();
        if (length <= 0 || length > 1024*1024) throw std::runtime_error("expected a nonempty XML file up to 1 MiB");
        std::string xml(static_cast<std::size_t>(length), '\0');
        if (!file.seekg(0).read(xml.data(), length)) throw std::runtime_error("cannot read file");
        std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
            xmlReadMemory(xml.data(), static_cast<int>(xml.size()), path.string().c_str(), nullptr,
                          XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING), xmlFreeDoc);
        if (!doc) {
            auto error = xmlGetLastError();
            throw std::runtime_error(error && error->message ?
                "line " + std::to_string(error->line) + ": " + error->message : "invalid XML");
        }
        PipelineTimingConfig config;
        config.source = path;
        parse(doc.get(), config);
        return config;
    } catch (const std::exception& e) {
        throw std::runtime_error(path.string() + ": " + e.what());
    }
}
