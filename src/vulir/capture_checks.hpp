#pragma once

#include "project.hpp"
#include "component/generator_detail.hpp"
#include <fstream>

namespace vulir::detail {
namespace fs = std::filesystem;

// Both snapshot formats analyze one Revision with the same consistency checks.
// Keep borrowed provider views alive and stable until the analysis is complete.
class CaptureChecks {
    using FileIndex = std::map<string,fs::file_time_type>;
    const Revision &input;
    const BuildOptions &options;
    uint64_t generation;
    FileIndex index;
    string libraryDigest;
    std::map<fs::path,string> checks;

    static void require(bool condition, const string &key) {
        if (!condition) throw VulException("VULIR snapshot: " + key);
    }

    FileIndex indexFiles() const {
        const auto &root = input.design.environment.project_dir;
        const auto &imports = options.imports;
        FileIndex result;
        if (root.empty()) return result;
        for (auto it = fs::recursive_directory_iterator(fs::canonical(root)); it != fs::recursive_directory_iterator(); ++it) {
            if (it->is_directory()) {
                if (imports.directories.contains(it->path()) || it->path() == imports.options.cache)
                    it.disable_recursion_pending();
            } else if (it->is_regular_file()) result.emplace(it->path().string(),it->last_write_time());
        }
        return result;
    }

    void remember(const fs::path &path) {
        if (!path.empty()) checks.emplace(path,vulcomponent::digest(read(path)));
    }

public:
    static string read(const fs::path &path) {
        require(fs::is_regular_file(fs::symlink_status(path)), "missing file " + path.string());
        std::ifstream in(path, std::ios::binary);
        string bytes(fs::file_size(path), '\0');
        require(bool(in.read(bytes.data(),bytes.size())), "cannot read " + path.string());
        return bytes;
    }

    CaptureChecks(const Revision &revision, const BuildOptions &opts)
        : input(revision), options(opts),
          generation(opts.providerVersion ? opts.providerVersion() : revision.generation),
          index(indexFiles()), libraryDigest(vulcomponent::detail::treeDigest(opts.library)) {
        if (options.backendFor(input.design.document) == VulComponentBackend::RTL)
            remember(options.config_dir/"pipeline-delays.json");
        for (const auto &[_, path] : options.driver_headers)
            if (fs::is_regular_file(fs::symlink_status(path))) remember(path);
        remember(options.trace_file);
        remember(options.break_file);
    }

    Analysis analyze(std::map<string,UnitBundle> &children) {
        Project project;
        auto replaced = project.execute(ReplaceDesign{input.design});
        if (!replaced.ok()) raiseDiagnostic(replaced.status);
        project.setLookup([&](const string &name) -> optional<UnitView> {
            if (!input.lookup) return {};
            auto child = input.lookup(name);
            if (!child) return {};
            if (!input.design.environment.project_dir.empty() && !child->source().file.empty() &&
                fs::is_regular_file(child->source().file)) remember(child->source().file);
            auto bundle = UnitBundle::own(projectSourceKey(name), *child);
            return children.emplace(name, std::move(bundle)).first->second.view();
        });
        auto result = project.analyze(options);
        if (!result.ok()) raiseDiagnostic(result.status);
        return result;
    }

    void verify(const VulStaticProject &built) const {
        require(libraryDigest == vulcomponent::detail::treeDigest(options.library), "runtime changed during capture");
        for (const auto &[key,pkg] : built.components) {
            if (!pkg->artifact_key.empty()) continue;
            // The extracted tree remains stable even when the caller replaces the ZIP.
            if (!pkg->archive_digest.empty())
                require(fs::is_regular_file(fs::symlink_status(pkg->origin)) &&
                        vulcomponent::detail::treeDigest(pkg->origin) == pkg->archive_digest,
                        "changed component archive " + key + ": " + pkg->origin.string());
            auto path = pkg->single_file ? pkg->origin : pkg->root;
            require(vulcomponent::detail::treeDigest(path,options.imports.options.cache,true) == pkg->digest,
                    "changed component " + key);
        }
        for (const auto &[file,hash] : checks)
            require(vulcomponent::digest(read(file)) == hash, "changed input " + file.string());
        require(index == indexFiles(), "project files changed during capture");
        require(!options.providerVersion || options.providerVersion() == generation, "provider changed during capture");
    }
};
} // namespace vulir::detail
