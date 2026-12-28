#pragma once

#include "reader.hpp"
#include "storage.hpp"
#include "validation.hpp"
#include <optional>

namespace vulir {
struct StaticSnapshot::Data {
    string serialized;
    std::optional<string> debug;
    statics::Blobs blobs;
    StaticProject project;
    vulcomponent::BuildTarget target;

    Data(string raw, std::optional<string> locations, statics::Blobs files, StaticProject normalized)
        : serialized(std::move(raw)), debug(std::move(locations)), blobs(std::move(files)),
          project(std::move(normalized)) {
        const auto &record = project.target();
        target.backend = record.at("route") == "sim" ? "sim" : "rtl";
        target.route = record.at("route") == "circt" ? "circt" : "native";
        record.at("vendor").get_to(target.vendor);
        record.at("family").get_to(target.family);
        record.at("release").get_to(target.release);
    }
};

namespace statics {
std::filesystem::path outputDirectory(const std::filesystem::path &);
void writePackage(const std::filesystem::path &, const string &, const Blobs &, const std::optional<string> & = {});
} // namespace statics
} // namespace vulir
