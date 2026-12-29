#pragma once
#include "vulir/project.hpp"
#include "vulir/staticizer/bindings.hpp"

namespace vulhost {
struct Input {
    std::string ir, main, top, project, library, config, cache;
    std::vector<std::string> components, libraries, bindings, trust;
    std::map<std::string, std::string> assets, headers;
    std::shared_ptr<vulir::MissingUnit> missing;
    bool trackFiles = false; // A CLI capture must recheck the original files. Server loads are detached.
};

struct Command {
    Input input;
    std::string backend, out, snapshot, staticInput, exportMissingUnit;
    bool emitStatic = false;
};
Command parseCommand(int argc, char **argv, bool full);
std::filesystem::path outputDirectory(std::filesystem::path path);

inline void check(const vulir::Diagnostic &status) {
    if (!status.ok()) vulir::raiseDiagnostic(status);
}

// Text conversion and the legacy package reader are supplied only by FULL.
class DraftHost {
    using SourceLoader = vulir::Design (*)(const Input &, const vulcomponent::Imports &);
    vulir::BuildOptions base_;
    std::shared_ptr<const std::filesystem::path> resources_;
    std::vector<std::filesystem::path> directories_;
protected:
    vulir::Project project_;
public:
    explicit DraftHost(const Input &, SourceLoader source = nullptr, vulcomponent::PackageReader text = {});
    vulir::BuildOptions options(const std::string &backend, const std::filesystem::path &out,
                                const std::filesystem::path &missing = {}) const;
    vulir::Revision revision() const { return project_.readRevision(); }
};
} // namespace vulhost
