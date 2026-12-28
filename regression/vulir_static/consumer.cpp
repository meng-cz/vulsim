#include "vulir/static.hpp"

#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;
using namespace vulir;

void checkStaticCalls();

namespace {
void compare(const fs::path &root, const GeneratedFiles &memory) {
    size_t count = 0;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        const auto name = entry.path().lexically_relative(root).generic_string();
        std::ifstream input(entry.path(), std::ios::binary);
        std::ostringstream data;
        data << input.rdbuf();
        if (!memory.files.contains(name) || data.str() != memory.files.at(name))
            throw std::runtime_error("Memory/directory bytes differ: " + name);
        const bool executable = (entry.status().permissions() & fs::perms::owner_exec) != fs::perms::none;
        if (executable != memory.executables.contains(name))
            throw std::runtime_error("Memory/directory executable bit differs: " + name);
        ++count;
    }
    if (!count || count != memory.files.size()) throw std::runtime_error("Different sink file counts");
}

void dump(const StaticProject &project, const fs::path &path) {
    nlohmann::json result{{"globals",project.globals()},{"definitions",nlohmann::json::array()}};
    for (const auto &definition : project.definitions()) result["definitions"].push_back(definition);
    if (project.driver()) result["driver"] = *project.driver();
    std::ofstream file(path);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file << result;
}
} // namespace

int main(int argc, char **argv) try {
    if (argc < 3) return 2;
    bool repeat = false, detach = false, validate = false;
    fs::path copy, decoded;
    for (int i = 3; i < argc; ++i) {
        const string flag = argv[i];
        if (flag == "--repeat") repeat = true;
        else if (flag == "--detach") detach = true;
        else if (flag == "--validate") validate = true;
        else if (flag == "--resave" && i+1 < argc) copy = argv[++i];
        else if (flag == "--dump" && i+1 < argc) decoded = argv[++i];
        else return 2;
    }
    const auto snapshot = loadStatic(argv[1]);
    const auto id = snapshot.id();
    const auto &project = snapshot.project();
    const auto &root = project.instances().at(project.top());
    const auto definition = project.definitions().at(root.at("definition").get<string>());
    if (!decoded.empty()) dump(project, decoded);
    if (detach) {
        // The caller supplies a disposable copy. Only remove the specific validated package.
        fs::remove_all(argv[1]);
    }
    if (!copy.empty()) {
        saveStatic(snapshot,copy);
        if (loadStatic(copy).id() != id) throw std::runtime_error("Resaved ID changed");
    }
    if (!validate) {
        StaticHost host;
        host.temporaryDirectory = fs::temp_directory_path() / "static-host";
        if (!fs::create_directory(host.temporaryDirectory)) throw std::runtime_error("Host directory busy");
        auto emit = [&](ArtifactSink &sink, bool success = true) {
            auto result = emitStatic(snapshot,sink,host);
            if (!fs::is_empty(host.temporaryDirectory)) throw std::runtime_error("Temporary inputs retained");
            if (result.ok() != success || result.state != (success ? ProjectState::Buildable : ProjectState::Valid))
                throw std::runtime_error("Unexpected emitStatic status: " + result.status.message);
        };
        DirectorySink disk(argv[2]);
        emit(disk);
        if (repeat) {
            emit(disk,false);
            for (int i = 0; i < 2; ++i) {
                MemorySink memory;
                emit(memory);
                compare(disk.destination(),memory.output);
            }
        }
        fs::remove(host.temporaryDirectory);
    }
    if (snapshot.id() != id || project.definitions().at(root.at("definition").get<string>()) != definition)
        throw std::runtime_error("Consumption changed the loaded project");
    checkStaticCalls();
    std::cout << "snapshot=" << id << '\n';
    return 0;
} catch (const std::exception &error) {
    const auto diagnostic = diagnose({},error);
    std::cerr << diagnostic.name() << " at " << diagnostic.path << ": " << diagnostic.message << '\n';
    return 1;
}
