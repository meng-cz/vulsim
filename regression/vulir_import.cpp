// A backend host with no VulCPP library, search path, or source provider.
#include "vulir/draft.hpp"
#include "vulir/project.hpp"
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace vulir;

void writeFiles(const GeneratedFiles &result, const fs::path &dir) {
    if (!result.ok()) throw std::runtime_error(result.status.message);
    for (const auto &[name, bytes] : result.files) {
        const auto path = outputPath(dir, name);
        fs::create_directories(path.parent_path());
        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(path, std::ios::binary);
        file << bytes;
        file.close();
        if (result.executables.contains(name))
            fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
    }
}

int main(int argc, char **argv) try {
    if (argc != 4) return 2;
    const fs::path out = argv[2];
    std::ifstream input(argv[1], std::ios::binary);
    string bytes(std::istreambuf_iterator<char>{input}, {});
    auto draft = decodeDraft(bytes);
    if (!draft.ok()) throw std::runtime_error(draft.status.message);
    Project project;
    auto load = project.execute(ReplaceDesign{Design{std::move(*draft.value)}});
    if (!load.ok()) throw std::runtime_error(load.status.message);
    if (project.lookup() || project.design().environment != Environment{}) return 3;
    BuildOptions options;
    options.journal = true;
    options.test_driver = true;
    auto result = project.analyze(options);
    if (!result.ok()) throw std::runtime_error(result.status.message);
    std::ofstream(out / "imported.json") << result.view().json();
    writeFiles(project.simgen(options), out / "sim");
    writeFiles(project.rtlgen(options), out / "rtl");
    if (string(argv[3]) == "1") {
        options.circt = true;
        writeFiles(project.rtlgen(options), out / "circt");
    }
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
