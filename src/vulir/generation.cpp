#include "generation.hpp"
#include "component/generator_detail.hpp"

#include <fstream>

namespace vulir::detail {
namespace fs = std::filesystem;
namespace {
// Runtime and component data can contain arbitrary bytes. Only rewrite the
// compiler's own debug references to its short-lived staging directory.
void relocate(string &bytes, const string &name, const fs::path &root) {
    if (name.starts_with("components/") || name.starts_with("component-debug/")) return;
    if (!name.ends_with(".sv") && !name.ends_with(".dbgmap") && !name.ends_with(".signals") &&
        !name.ends_with(".dbg") && !name.ends_with(".logic.cpp")) return;
    const string prefix = root.generic_string() + "/";
    for (auto at = bytes.find(prefix); at != string::npos; at = bytes.find(prefix, at))
        bytes.erase(at, prefix.size());
}

GeneratedFiles collect(const fs::path &root, const ProjectStatus &validated) {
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
        if ((status.permissions() & fs::perms::owner_exec) != fs::perms::none)
            output.executables.insert(name);
        output.files.emplace(std::move(name), std::move(bytes));
    }
    output.state = ProjectState::Buildable;
    return output;
}
} // namespace

GeneratedFiles generate(const Project &input, BuildOptions options, VulComponentBackend backend, Emitter emit) {
    options.backend = backend;
    auto built = input.analyze(options);
    if (!built.ok()) return {std::move(built)};
    auto fallback = ErrorCode::IR_IO;
    try {
        auto root = vulcomponent::detail::temporaryDirectory(fs::temp_directory_path());
        if (built.project.sim_top && !options.release) options.test_driver = true;
        fallback = ErrorCode::IR_GENERATION;
        emit(built.project, *root, options);
        fallback = ErrorCode::IR_IO;
        return collect(*root, built);
    } catch (const fs::filesystem_error &error) {
        built.status = failure(ErrorCode::IR_IO, error.what());
    } catch (const std::exception &error) {
        built.status = diagnose(input.document(), error, fallback);
    }
    return {std::move(built)};
}
} // namespace vulir::detail
