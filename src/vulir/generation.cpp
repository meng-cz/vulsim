#include "generation.hpp"
#include "module/instance.hpp"
#include "component/generator_detail.hpp"

#include <cstring>
#include <fstream>

namespace vulir::detail {
namespace fs = std::filesystem;
namespace {
// Compact retained spans in place. A large .dbg file may repeat the staging
// path a million times, so shifting the entire suffix on each hit is costly.
template<class Length>
void removePaths(string &bytes, const string &prefix, Length length) {
    size_t read = 0, write = 0;
    auto retain = [&](size_t end) {
        if (read != write && end != read)
            std::memmove(bytes.data() + write, bytes.data() + read, end - read);
        write += end - read;
        read = end;
    };
    for (auto pos = bytes.find(prefix); pos != string::npos; pos = bytes.find(prefix, read)) {
        const auto count = length(read, pos);
        retain(pos + (count == 0));
        read += count;
    }
    retain(bytes.size());
    bytes.resize(write);
}

// Runtime and component data can contain arbitrary bytes. Only rewrite the
// compiler's own debug references to its short-lived staging directory.
void relocate(string &bytes, const string &name, const fs::path &root) {
    if (name.starts_with("components/") || name.starts_with("component-debug/")) return;
    if (!name.ends_with(".sv") && !name.ends_with(".dbgmap") && !name.ends_with(".signals") &&
        !name.ends_with(".dbg") && !name.ends_with(".logic.cpp")) return;
    if (name.ends_with(".sv")) {
        // CIRCT includes its temporary MLIR input in source location comments.
        const string folder = fs::temp_directory_path().generic_string() + "/rtlzz-circt-";
        bool comment = false;
        removePaths(bytes, folder, [&](size_t start, size_t pos) -> size_t {
            for (size_t i = start; i < pos; ++i) {
                if (bytes[i] == '\n') comment = false;
                if (i + 1 < pos && bytes[i] == '/' && bytes[i + 1] == '/') comment = true;
            }
            // The first slash of the match can complete "//". If removed,
            // that pair no longer starts a comment for subsequent matches.
            if (!comment && (pos == start || bytes[pos - 1] != '/')) return 0;
            const auto end = bytes.find_first_not_of("0123456789-", pos + folder.size());
            if (end == string::npos || bytes.compare(end, 12, "/input.mlir:") != 0) {
                comment = true;
                return 0;
            }
            return end + 1 - pos;
        });
    }
    const string prefix = root.generic_string() + "/";
    removePaths(bytes, prefix, [&](size_t, size_t) { return prefix.size(); });
}

GeneratedFiles collect(const fs::path &root, const ProjectStatus &validated, bool directory) {
    GeneratedFiles output{validated};
    for (const auto &item : fs::recursive_directory_iterator(root)) {
        const auto status = item.symlink_status();
        if (fs::is_directory(status)) continue;
        const auto relative = item.path().lexically_relative(root);
        const auto path = outputPath(root, relative);
        if (!fs::is_regular_file(status))
            throw VulException("Unexpected output file type: " + relative.generic_string());
        auto name = relative.generic_string();
        std::ifstream stream;
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream.open(path, std::ios::binary);
        string bytes(item.file_size(), '\0');
        if (!bytes.empty()) stream.read(bytes.data(), bytes.size());
        relocate(bytes, name, root);
        if (directory) {
            std::ofstream file;
            file.exceptions(std::ios::badbit | std::ios::failbit);
            file.open(path,std::ios::binary);
            file << bytes;
            file.close();
            continue;
        }
        if ((status.permissions() & fs::perms::owner_exec) != fs::perms::none)
            output.executables.insert(name);
        output.files.emplace(std::move(name), std::move(bytes));
    }
    output.state = ProjectState::Buildable;
    return output;
}
} // namespace

ProjectStatus deliver(Analysis &built, const BuildOptions &options, Emitter emit, ArtifactSink &sink,
                      const Document &document) {
    ProjectStatus result = built;
    if (!built.ok()) return result;
    auto fallback = ErrorCode::IR_IO;
    try {
        const auto dest = sink.destination();
        if (!dest.empty()) {
            fs::create_directories(dest.parent_path());
            if (fs::exists(dest) && (!fs::is_directory(dest) || !fs::is_empty(dest)))
                throw VulException("Expected an empty output directory: " + dest.string());
        }
        auto stage = vulcomponent::detail::temporaryDirectory(dest.empty() ? fs::temp_directory_path() : dest.parent_path());
        const auto root = *stage / "output";
        fs::create_directory(root);
        fallback = ErrorCode::IR_GENERATION;
        auto opts = options;
        if (built.project.sim_top && !opts.release) opts.test_driver = true;
        // In-process hosts can have other threads. Only the CLI coordinator
        // may fork parallel RTL workers.
        if (!opts.processes) throw VulException("Expected positive process count");
        opts.processes = 1;
        emit(built.project, root, opts);
        fallback = ErrorCode::IR_IO;
        auto files = collect(root,built,!dest.empty());
        if (dest.empty()) sink.publish(std::move(files));
        else fs::rename(root,dest);
        result.state = ProjectState::Buildable;
    } catch (const fs::filesystem_error &error) {
        result.status = failure(ErrorCode::IR_IO,error.what());
    } catch (const std::exception &error) {
        result.status = diagnose(document,error,fallback);
    }
    return result;
}

GeneratedFiles generate(const Project &input, BuildOptions options, VulComponentBackend backend, Emitter emit) {
    options.backend = backend;
    auto built = input.analyze(options);
    MemorySink memory;
    auto result = deliver(built,options,emit,memory,input.document());
    if (!result.ok()) return {std::move(result)};
    return std::move(memory.output);
}

ProjectStatus reuse(const Analysis &built, const BuildOptions &options, VulComponentBackend backend,
                    Emitter emit, ArtifactSink &sink) {
    if (backend != options.backend) {
        ProjectStatus result = built;
        result.status = failure(ErrorCode::IR_BIND, "Snapshot backend mismatch, capture again");
        return result;
    }
    Analysis copy = built;
    using Pointer = std::shared_ptr<VulStaticModuleInstance>;
    auto clone = [&](auto &&self, const Pointer &source, const Pointer &parent) -> Pointer {
        auto node = std::make_shared<VulStaticModuleInstance>(*source);
        node->parent = parent;
        if (source == built.project.top_module_instance) copy.project.top_module_instance = node;
        for (auto &child : node->children) child = self(self,child,node);
        return node;
    };
    if (built.project.sim_top) copy.project.sim_top = clone(clone,built.project.sim_top,{});
    else clone(clone,built.project.top_module_instance,{});
    return deliver(copy,options,emit,sink);
}
} // namespace vulir::detail
