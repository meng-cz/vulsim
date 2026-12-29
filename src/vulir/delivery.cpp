#include "emission/names.hpp"
#include "static/emission.hpp"
#include "static/storage.hpp"
#include "emission/groups.hpp"
#include "module/instance.hpp"
#include "module/definition.hpp"

#include <cstring>
#include <fstream>

namespace vulir::statics {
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
void relocate(string &bytes, const string &name, const fs::path &root, const string &hls = {}) {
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
    removePaths(bytes, prefix, [&](size_t, size_t pos) -> size_t {
        // CLI output is persistent. Strip only references to this module's
        // intermediate HLS file (and its generated pipeline translation units).
        if (!hls.empty() && bytes.compare(pos + prefix.size(), hls.size(), hls) != 0) return 0;
        return prefix.size();
    });
}

string readArtifact(const fs::path &path, uintmax_t size) {
    std::ifstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.open(path, std::ios::binary);
    string bytes(size, '\0');
    if (!bytes.empty()) stream.read(bytes.data(), bytes.size());
    return bytes;
}

void writeArtifact(const fs::path &path, const string &bytes) {
    std::ofstream file;
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(path, std::ios::binary);
    file << bytes;
    file.close();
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
        const auto size = item.file_size();
        auto bytes = readArtifact(path, size);
        relocate(bytes, name, root);
        if (directory) {
            if (bytes.size() != size) writeArtifact(path, bytes);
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

// The CLI emits in place to retain failure diagnostics. Run only after every
// worker has succeeded, and never touch component files or source maps.
void finishRtl(const Emission &input, const fs::path &root) {
    for (const auto &group : groupModuleDefinitions(input.project.top_module_instance)) {
        const auto &module = *group.instances.front();
        if (module.definition->external()) continue;
        const auto sv = emission::rtlConcreteSvPath(module);
        const auto hls = emission::rtlConcreteHlsPath(module);
        auto normalize = [&](const string &name) {
            const auto path = outputPath(root, name);
            if (!fs::is_regular_file(fs::symlink_status(path))) return;
            const auto size = fs::file_size(path);
            auto bytes = readArtifact(path, size);
            relocate(bytes, name, root, hls);
            if (bytes.size() != size) writeArtifact(path, bytes);
        };
        normalize(sv);
        if (!input.options.release) normalize(sv + ".dbg");
    }
}

ProjectStatus deliver(const ProjectStatus &built, const Emission &input, Emitter emit, ArtifactSink &sink,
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
        auto stage = temporaryDirectory(dest.empty() ? fs::temp_directory_path() : dest.parent_path());
        const auto root = *stage / "output";
        fs::create_directory(root);
        fallback = ErrorCode::IR_GENERATION;
        emit(input, root);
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
} // namespace vulir::statics
