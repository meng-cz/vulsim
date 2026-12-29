#include "draft_host.hpp"
#include "component/generator_detail.hpp"
#include "resource_utils.hpp"
#include "vulir/draft.hpp"

#include <algorithm>
#include <fstream>

namespace vulhost {
namespace fs = std::filesystem;
using std::string;
using vulir::ErrorCode;

Command parseCommand(int argc, char **argv, bool full) {
    Command command;
    auto &input = command.input;
    bool draftOptions = false;
    for (int i = 1; i < argc; ++i) {
        const string arg = argv[i];
        auto value = [&]() -> string {
            if (++i == argc || !*argv[i] || *argv[i] == '-')
                throw std::invalid_argument("Missing value for " + arg);
            return argv[i];
        };
        auto assign = [&](string &field) {
            if (!field.empty()) throw std::invalid_argument("Duplicate option " + arg);
            field = value();
        };
        if (arg == "-o" || arg == "--out") { assign(command.out); continue; }
        if (full && arg == "--snapshot") { assign(command.snapshot); continue; }
        if (full && arg == "--static") { assign(command.staticInput); continue; }

        draftOptions = true;
        if (arg == "--ir") assign(input.ir);
        else if (full && arg == "--emit-static") {
            if (command.emitStatic) throw std::invalid_argument("Duplicate option " + arg);
            command.emitStatic = true;
        } else if (arg == "--backend") assign(command.backend);
        else if (arg == "--vullib") assign(input.library);
        else if (arg == "--config-dir") assign(input.config);
        else if (arg == "--cache") assign(input.cache);
        else if (arg == "--trust") input.trust.push_back(value());
        else if (arg == "--unit-binding") input.bindings.push_back(value());
        else if (!full && arg == "--export-missing-unit") assign(command.exportMissingUnit);
        else if (arg == "-c" || arg == "--component") input.components.push_back(value());
        else if (arg == "-C" || arg == "--component-lib") input.libraries.push_back(value());
        else if (arg == "--asset" || arg == "--header") {
            const auto binding = value();
            const auto pos = binding.find('=');
            const bool asset = arg == "--asset";
            if (!pos || pos == string::npos || pos + 1 == binding.size())
                throw std::invalid_argument(asset ? "Expected --asset SLOT=PATH" : "Expected --header NAME=FILE");
            auto &bindings = asset ? input.assets : input.headers;
            const auto name = binding.substr(0, pos);
            if (!bindings.emplace(name, binding.substr(pos + 1)).second)
                throw std::invalid_argument((asset ? "IR_BIND: Duplicate asset slot " : "IR_BIND: Duplicate header name ") + name);
        } else throw std::invalid_argument("Unknown option " + arg);
    }
    if (command.out.empty()) throw std::invalid_argument("Missing -o/--out");
    if (!command.snapshot.empty() || !command.staticInput.empty()) {
        if (!command.snapshot.empty() && !command.staticInput.empty())
            throw std::invalid_argument("--static and --snapshot are mutually exclusive");
        if (draftOptions)
            throw std::invalid_argument((command.snapshot.empty() ? string("--static") : string("--snapshot")) +
                                        " only accepts -o/--out");
    } else {
        if (input.ir.empty() || command.backend.empty()) throw std::invalid_argument("Expected --ir and --backend");
        input.trackFiles = !full || command.emitStatic;
    }
    return command;
}

namespace {
// Resolve once on the first load. A rebuild can unlink the executable while
// a server is running, leaving /proc/self/exe pointing at a deleted inode.
const fs::path &toolDirectory() {
    static const auto bin = fs::canonical("/proc/self/exe").parent_path();
    return bin;
}

using Fingerprint = std::pair<string, bool>;
using Files = std::map<fs::path, Fingerprint>;

Fingerprint fingerprint(const fs::path &file) {
    const auto source = fs::canonical(file);
    if (!fs::is_regular_file(source)) throw std::runtime_error("Expected a file: " + file.string());
    return {vulcomponent::detail::treeDigest(source),
            (fs::status(source).permissions() & fs::perms::owner_exec) != fs::perms::none};
}

vulir::Design loadDraft(const Input &input, Files &files) {
    if (!input.main.empty() || !input.top.empty() || !input.project.empty())
        throw std::invalid_argument("ir cannot be combined with main, top or project");
    if (!fs::is_regular_file(input.ir)) throw std::runtime_error("Expected VULIR file: " + input.ir);
    std::ifstream file(input.ir, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot open " + input.ir);
    string bytes(std::istreambuf_iterator<char>{file}, {});
    auto draft = vulir::decodeDraft(bytes);
    check(draft.status);
    if (input.trackFiles)
        files.emplace(input.ir, Fingerprint{vulcomponent::digest(bytes),
            (fs::status(input.ir).permissions() & fs::perms::owner_exec) != fs::perms::none});
    return {std::move(*draft.value)};
}

// Core uses the same relative name for resource lookup and artifact output.
// Isolate explicit host paths from both the source tree and the saved snapshot.
std::shared_ptr<const fs::path> bindAssets(vulir::Design &design, const Input &input, Files &files) {
    if (input.assets.empty()) return {};
    auto root = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
    auto &env = design.environment;
    std::map<string, fs::path> sources;
    for (const auto &[slot, path] : input.assets) {
        if (std::none_of(design.document.imports.begin(), design.document.imports.end(),
                         [&](const auto &item) { return item.kind == "asset" && item.slot == slot; }))
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IMPORT, "Unknown asset slot " + slot, "/imports"));
        env.assets[slot] = fs::path(path).filename().string();
    }
    for (const auto &[slot, name] : env.assets) {
        const auto dest = vulir::outputPath(*root, name);
        auto it = input.assets.find(slot);
        const auto src = it != input.assets.end() ? fs::path(it->second) :
            env.discover.contains(slot) ? vulresource::findShallowestProjectResource(env.project_dir, name) :
                                           fs::path(env.project_dir) / name;
        if (!fs::is_regular_file(src))
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IMPORT, "Missing ROM " + slot + ": " + src.string(), "/imports"));
        auto [other, added] = sources.emplace(name, src);
        if (!added) {
            if (!fs::equivalent(other->second, src))
                vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_BIND, "Conflicting ROM output " + name, "/imports"));
        } else {
            fs::create_directories(dest.parent_path());
            fs::copy_file(src, dest);
        }
        if (input.trackFiles) files.emplace(src, fingerprint(dest));
    }
    env.project_dir = root->string();
    env.discover.clear();
    return root;
}

bool contains(const fs::path &parent, const fs::path &child) {
    return std::mismatch(parent.begin(), parent.end(), child.begin(), child.end()).first == parent.end();
}

void checkSnapshotParents(fs::path dir) {
    for (; dir.has_relative_path(); dir = dir.parent_path()) {
        if (fs::is_directory(dir / "blobs") &&
            (fs::is_regular_file(dir / "static.json") || fs::is_regular_file(dir / "manifest.json")))
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IO, "Output inside a snapshot: " + dir.string()));
    }
}
} // namespace

fs::path outputDirectory(fs::path path) {
    if (!path.has_filename()) path = path.parent_path();
    if (!path.has_filename() || path.filename() == "." || path.filename() == "..")
        throw std::invalid_argument("Expected a named output directory");
    const auto dest = fs::weakly_canonical(fs::absolute(path).parent_path()) / path.filename();
    const auto status = fs::symlink_status(dest);
    if (fs::exists(status) && (!fs::is_directory(status) || !fs::is_empty(dest)))
        throw std::runtime_error("Expected an empty output directory: " + path.string());
    checkSnapshotParents(dest.parent_path());
    return dest;
}

DraftHost::DraftHost(const Input &input, SourceLoader source, vulcomponent::PackageReader text) {
    const auto &bin = toolDirectory();
    base_.library = input.library.empty() ? (bin / "vullib").string() : input.library;
    base_.config_dir = input.config.empty() ? bin / "config" : fs::path(input.config);
    directories_ = {base_.library, base_.config_dir};
    directories_.insert(directories_.end(), input.libraries.begin(), input.libraries.end());
    base_.imports = vulcomponent::Imports(input.components, input.libraries);
    base_.imports.options.trust = input.trust;
    base_.imports.options.cache = input.cache;

    Files files;
    if (input.ir.empty() && !source) throw std::invalid_argument("Expected --ir");
    auto design = input.ir.empty() ? source(input, base_.imports) : loadDraft(input, files);
    check(vulir::checkSyntax(design.document));
    if (!design.document.entry)
        vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_ENTRY, "Missing project entry", "/entry"));
    if (!input.ir.empty()) base_.driver_header_root = fs::absolute(input.ir).parent_path();
    for (const auto &[name, path] : input.headers) {
        base_.driver_headers.emplace(name, fs::absolute(path));
        if (input.trackFiles && fs::is_regular_file(path)) files.emplace(path, fingerprint(path));
    }
    resources_ = bindAssets(design, input, files);
    check(project_.execute(vulir::ReplaceDesign{std::move(design)}).status);
    project_.clearHistory();

    if (!files.empty()) base_.providerVersion = [files=std::move(files)]() -> uint64_t {
        for (const auto &[file, expected] : files) {
            try {
                if (fingerprint(file) == expected) continue;
            } catch (const std::exception &error) {
                vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_STALE, "Changed input " + file.string() + ": " + error.what()));
            }
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_STALE, "Changed input " + file.string()));
        }
        return 0;
    };
    if (text && input.bindings.empty()) base_.packages = std::move(text);
    else vulir::bindPackageUnits(base_, input.bindings, input.missing);
}

vulir::BuildOptions DraftHost::options(const string &backend, const fs::path &out, const fs::path &missing) const {
    if (backend != "sim" && backend != "rtl" && backend != "circt")
        throw std::invalid_argument("Expected backend sim, rtl or circt");
    auto checkDestination = [&](const fs::path &destination) {
        base_.imports.validateOutputPath(destination);
        for (const auto &path : directories_) {
            const auto dir = fs::weakly_canonical(fs::absolute(path));
            if (contains(dir, destination) || contains(destination, dir))
                vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IO, "Output overlaps input directory " + dir.string()));
        }
    };
    checkDestination(out);
    if (!missing.empty()) {
        checkDestination(missing);
        if (fs::exists(fs::symlink_status(missing)))
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IO, "Expected a new request directory: " + missing.string()));
        if (contains(out, missing) || contains(missing, out))
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IO, "Request directory overlaps candidate output"));
    }
    const auto &configured = base_.imports.options.cache;
    if (!configured.empty() || !missing.empty()) {
        const auto cache = fs::weakly_canonical(fs::absolute(configured.empty()
            ? vulcomponent::detail::defaultCacheDirectory() : configured));
        if (!configured.empty()) {
            checkSnapshotParents(cache);
            checkDestination(cache);
        }
        if (contains(out, cache) || contains(cache, out) ||
            (!missing.empty() && (contains(missing, cache) || contains(cache, missing))))
            vulir::raiseDiagnostic(vulir::failure(ErrorCode::IR_IO, "Output overlaps component cache " + cache.string()));
    }
    auto opts = base_;
    opts.backend = backend == "sim" ? VulComponentBackend::Simulation : VulComponentBackend::RTL;
    opts.circt = backend == "circt";
    return opts;
}
} // namespace vulhost
