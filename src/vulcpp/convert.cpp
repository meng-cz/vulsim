#include "convert.hpp"
#include "discovery.hpp"
#include "reader.hpp"
#include "source_files.hpp"
#include "vulir/validate.hpp"
#include "vulir/unit_binding.hpp"

#include <tuple>

namespace vulcpp {
namespace {
using namespace vulir;
namespace fs = std::filesystem;

ConversionResult error(const Design &design, const std::exception &exception) {
    auto code = dynamic_cast<const fs::filesystem_error *>(&exception) ? ErrorCode::IR_IO : ErrorCode::IR_SCHEMA;
    auto status = diagnose(design.document, exception, code);
    if (auto it = design.environment.sources.find(status.unit_id); it != design.environment.sources.end() &&
        status.message.find(it->second.file) == string::npos)
        status.message = it->second.file + ": " + status.message;
    return {std::move(status)};
}

FileRole inferRole(const fs::path &path) {
    if (path.extension() == vulsource::HeaderExtension) return FileRole::Header;
    if (path.extension() == vulsource::TestExtension) return FileRole::Harness;
    return path.filename() == "interface.vul" ? FileRole::Interface : FileRole::Module;
}

void collectModules(Design &design, detail::Sources &sources) {
    // Check every module name, including aliases, before eliminating repeated
    // files. Keep the chosen top and prefer a real path over a symlink.
    const auto top = detail::identity(sources.top);
    std::map<detail::FileIdentity, fs::path> selected;
    for (const auto &[name, files] : sources.files()) {
        if (files.sources.empty()) continue;
        const auto &first = files.sources.front();
        const auto id = detail::identity(first);
        auto check = [&](const fs::path &other) {
            if (other != first && detail::identity(other) != id)
                throw VulException("Multiple files found for module " + name + ": " +
                                   first.string() + " and " + other.string());
        };
        if (name == design.document.entry->top) check(sources.top);
        for (const auto &file : files.sources) {
            check(file);
            if (id == top) continue;
            auto [it, inserted] = selected.emplace(id, file);
            if (!inserted) {
                auto rank = [](const fs::path &p) {
                    return std::tuple(fs::is_symlink(p), p.stem(), p);
                };
                if (rank(file) < rank(it->second)) it->second = file;
            }
        }
    }
    std::map<string, fs::path> modules;
    for (const auto &[_, file] : selected) modules.emplace(file.stem().string(), file);
    for (const auto &[name, file] : modules) readUnit(design, name, file, FileRole::Module);
}
} // namespace

ConversionResult convertUnit(const fs::path &file, std::optional<FileRole> role) {
    Design design;
    try {
        if (!fs::is_regular_file(file))
            return {failure(ErrorCode::IR_IO, "Not a regular file: " + file.string())};
        const auto kind = role.value_or(inferRole(file));
        if (kind != FileRole::Header && kind != FileRole::Harness &&
            kind != FileRole::Module && kind != FileRole::Interface)
            return {failure(ErrorCode::IR_UNSUPPORTED, "Unsupported unit role for " + file.string())};
        readUnit(design, file.stem().string(), file, kind);
        return {{}, std::move(design)};
    } catch (const std::exception &e) {
        return error(design, e);
    }
}

ConversionResult convertPackageUnit(const fs::path &file, const binding::Identity &id) {
    Design design;
    try {
        id.validate();
        const bool model = !id.implementation.empty() && id.role != FileRole::Preview;
        readUnit(design, id.name, file, id.role, model);
        id.validateUnit(design.document);
        for (const auto &[slot,name] : design.environment.assets)
            id.check(id.resourcePath(name),"/assets/" + slot,"Invalid package ROM path");
        for (const auto &[_,headers] : design.environment.simulation_headers)
            for (const auto &name : headers)
                id.check(id.resourcePath(name),"/simulationHeaders","Invalid package header path");
        return {{}, std::move(design)};
    } catch (const std::exception &e) {
        return error(design,e);
    }
}

ConversionResult convertProject(const string &project_dir, const string &top_file_path,
                                const string &main_file_path, Search search) {
    Design design;
    try {
        auto sources = detail::readEntry(design, project_dir, top_file_path, main_file_path, std::move(search));
        collectModules(design, sources);
        return {{}, std::move(design)};
    } catch (const std::exception &e) {
        return error(design, e);
    }
}
} // namespace vulcpp
