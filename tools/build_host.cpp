#include "build_host.hpp"
#include "component/generator_detail.hpp"
#include "vcpp.hpp"
#include "vulcpp/convert.hpp"
#include "vulir/static_capture.hpp"

#include <fstream>

namespace vulhost {
namespace {
namespace fs = std::filesystem;
using std::string;

vulir::Design loadSource(const Input &input, const vulcomponent::Imports &imports) {
    if (input.main.empty() && input.top.empty())
        throw std::invalid_argument("Expected ir, main or top");
    vulcpp::Search search{imports.candidates, imports.directories};
    search.validate_top = [&](const auto &path) { imports.validateTop(path); };
    for (const auto &[slot, kind] : imports.slots) search.imports.push_back({kind, slot});
    auto converted = vulcpp::convertProject(input.project, input.top, input.main, std::move(search));
    check(converted.status);
    return std::move(*converted.value);
}

} // namespace

Session::Session(const Input &input) : DraftHost(input, loadSource, vulcpp::readPackage) {}

void Session::generate(const string &backend, const fs::path &out) const {
    const auto dest = outputDirectory(out);
    auto opts = options(backend, dest);
    auto result = backend == "sim" ? project_.simgen(opts) : project_.rtlgen(opts);
    check(result.status);
    fs::create_directories(dest.parent_path());
    auto stage = vulcomponent::detail::temporaryDirectory(dest.parent_path());
    const auto root = *stage / "output";
    for (const auto &[name, bytes] : result.files) {
        const auto path = vulir::outputPath(root, name);
        fs::create_directories(path.parent_path());
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(path, std::ios::binary);
        file << bytes;
        file.close();
        if (result.executables.contains(name))
            fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
    }
    fs::rename(root, dest);
}

string Session::exportSnapshot(const string &backend, const fs::path &out) const {
    const auto dest = outputDirectory(out);
    auto snapshot = vulir::captureSnapshot(project_.readRevision(), options(backend, dest));
    vulir::saveSnapshot(snapshot, dest);
    return snapshot.id();
}

string Session::exportStatic(const string &backend, const fs::path &out) const {
    const auto dest = outputDirectory(out);
    auto snapshot = vulir::freezeStatic(project_.readRevision(), options(backend, dest));
    vulir::saveStatic(snapshot, dest);
    return snapshot.id();
}

void buildStatic(const fs::path &snapshot, const fs::path &out) {
    vulir::DirectorySink sink(outputDirectory(out));
    auto saved = vulir::loadStatic(snapshot);
    check(vulir::emitStatic(saved, sink).status);
}

void replay(const fs::path &snapshot, const fs::path &out) {
    const auto dest = outputDirectory(out);
    auto saved = vulir::loadSnapshot(snapshot);
    auto frozen = vulir::analyzeSnapshot(saved);
    vulir::DirectorySink sink(dest);
    auto result = saved.request().target.backend == "sim" ? vulir::emitSim(frozen, sink)
                                                          : vulir::emitRtl(frozen, sink);
    check(result.status);
}
} // namespace vulhost
