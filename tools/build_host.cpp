#include "build_host.hpp"
#include "component/generator_detail.hpp"
#include "resource_utils.hpp"
#include "vcpp.hpp"
#include "vulcpp/convert.hpp"
#include "vulir/draft.hpp"
#include "vulir/static_capture.hpp"

#include <algorithm>
#include <fstream>

namespace vulhost {
namespace {
namespace fs = std::filesystem;
using std::string;

// Resolve once on the first load. A rebuild can unlink the executable while
// a server is running, leaving /proc/self/exe pointing at a deleted inode.
const fs::path &toolDirectory() {
    static const auto bin = fs::canonical("/proc/self/exe").parent_path();
    return bin;
}

void check(const vulir::Diagnostic &status) {
    if (!status.ok()) vulir::raiseDiagnostic(status);
}

vulir::Design load(const Input &input, const vulcomponent::Imports &imports) {
    if (!input.ir.empty()) {
        if (!input.main.empty() || !input.top.empty() || !input.project.empty())
            throw std::invalid_argument("ir cannot be combined with main, top or project");
        if (!fs::is_regular_file(input.ir)) throw std::runtime_error("Expected VULIR file: " + input.ir);
        std::ifstream file(input.ir, std::ios::binary);
        if (!file) throw std::runtime_error("Cannot open " + input.ir);
        string bytes(std::istreambuf_iterator<char>{file}, {});
        auto draft = vulir::decodeDraft(bytes);
        check(draft.status);
        return {std::move(*draft.value)};
    }
    if (input.main.empty() && input.top.empty())
        throw std::invalid_argument("Expected ir, main or top");
    vulcpp::Search search{imports.candidates, imports.directories};
    search.validate_top = [&](const auto &path) { imports.validateTop(path); };
    for (const auto &[slot, kind] : imports.slots) search.imports.push_back({kind, slot});
    auto converted = vulcpp::convertProject(input.project, input.top, input.main, std::move(search));
    check(converted.status);
    return std::move(*converted.value);
}

// Core uses the same relative name for resource lookup and artifact output.
// Isolate explicit host paths from both the source tree and the saved snapshot.
std::shared_ptr<const fs::path> bindAssets(vulir::Design &design, const Input &input) {
    if (input.assets.empty()) return {};
    auto root = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
    auto &env = design.environment;
    std::map<string, fs::path> sources;
    for (const auto &[slot, path] : input.assets) {
        if (std::none_of(design.document.imports.begin(), design.document.imports.end(),
                         [&](const auto &item) { return item.kind == "asset" && item.slot == slot; }))
            throw std::invalid_argument("Unknown asset slot " + slot);
        env.assets[slot] = fs::path(path).filename().string();
    }
    for (const auto &[slot, name] : env.assets) {
        const auto dest = vulir::outputPath(*root, name);
        auto it = input.assets.find(slot);
        const auto src = it != input.assets.end() ? fs::path(it->second) :
            env.discover.contains(slot) ? vulresource::findShallowestProjectResource(env.project_dir, name) :
                                           fs::path(env.project_dir) / name;
        if (!fs::is_regular_file(src)) throw std::runtime_error("Missing ROM " + slot + ": " + src.string());
        auto [other, added] = sources.emplace(name, src);
        if (!added) {
            if (!fs::equivalent(other->second, src)) throw std::runtime_error("Conflicting ROM output " + name);
            continue;
        }
        fs::create_directories(dest.parent_path());
        fs::copy_file(src, dest);
    }
    env.project_dir = root->string();
    env.discover.clear();
    return root;
}

fs::path outputDirectory(fs::path path) {
    if (!path.has_filename()) path = path.parent_path();
    if (!path.has_filename() || path.filename() == "." || path.filename() == "..")
        throw std::invalid_argument("Expected a named output directory");
    const auto status = fs::symlink_status(path);
    if (fs::exists(status) && (!fs::is_directory(status) || !fs::is_empty(path)))
        throw std::runtime_error("Expected an empty output directory: " + path.string());
    return fs::absolute(path);
}
} // namespace

Session::Session(const Input &input) : imports_(input.components, input.libraries), bin_(toolDirectory()) {
    auto design = load(input, imports_);
    check(vulir::checkSyntax(design.document));
    if (!design.document.entry) throw std::invalid_argument("Missing project entry");
    if (!input.ir.empty()) header_root_ = fs::absolute(input.ir).parent_path();
    for (const auto &[name, path] : input.headers) headers_.emplace(name, fs::absolute(path));
    resources_ = bindAssets(design, input);
    check(project_.execute(vulir::ReplaceDesign{std::move(design)}).status);
    project_.clearHistory();
}

vulir::BuildOptions Session::options(const string &backend, const fs::path &out) const {
    if (backend != "sim" && backend != "rtl" && backend != "circt")
        throw std::invalid_argument("Expected backend sim, rtl or circt");
    imports_.validateOutputPath(out);
    vulir::BuildOptions opts;
    opts.library = (bin_ / "vullib").string();
    opts.config_dir = bin_ / "config";
    opts.imports = imports_;
    opts.driver_header_root = header_root_;
    opts.driver_headers = headers_;
    opts.packages = vulcpp::readPackage;
    opts.backend = backend == "sim" ? VulComponentBackend::Simulation : VulComponentBackend::RTL;
    opts.circt = backend == "circt";
    return opts;
}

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
