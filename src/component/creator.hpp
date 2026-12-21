#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace vulcomponent {

struct CreatorParameter {
    std::string name;
    std::string value;
};

enum class CreatorPortKind { Request, Service, Query, AsyncEnq, AsyncDeq };

struct CreatorArgument {
    bool response = false;
    std::string name;
    std::string type;
};

struct CreatorPort {
    CreatorPortKind kind = CreatorPortKind::Request;
    std::string name;
    std::string type;
    bool handshake = false;
    std::string dimensions;
    std::string priority;
    std::vector<CreatorArgument> arguments;
    std::string width;
    bool isAsync() const { return kind == CreatorPortKind::AsyncEnq || kind == CreatorPortKind::AsyncDeq; }
};

struct ComponentDraft {
    std::string module;
    std::string header;
    std::vector<CreatorParameter> parameters;
    std::vector<CreatorPort> ports;
    bool rtl = false;
};

struct TemplateFile {
    std::filesystem::path path;
    std::string text;
};

std::vector<TemplateFile> previewComponent(const ComponentDraft &draft);
void writeComponent(const std::filesystem::path &directory, const std::vector<TemplateFile> &files);

} // namespace vulcomponent
