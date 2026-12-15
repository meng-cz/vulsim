#include "package.hpp"
#include "errormsg.hpp"

#include <json/json.hpp>
#include <miniz/miniz.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <set>

namespace vulcomponent {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

fs::path relativeFile(const std::string &name) {
    const fs::path path(name);
    if (name.empty() || name.find_first_of("\\:\"") != std::string::npos ||
        std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }) ||
        path.is_absolute() || path.generic_string() != name)
        throw VulException("Invalid component path: " + name);
    for (const auto &part : path) {
        if (part.empty() || part == "." || part == "..")
            throw VulException("Invalid component path: " + name);
    }
    return path;
}

struct ZipReader {
    mz_zip_archive zip{};
    ~ZipReader() { if (zip.m_pState) mz_zip_reader_end(&zip); }
};

std::shared_ptr<const fs::path> extract(const fs::path &file) {
    ZipReader archive;
    auto &zip = archive.zip;
    if (!mz_zip_reader_init_file(&zip, file.string().c_str(), 0))
        throw VulException("Cannot open component ZIP: " + file.string());

    struct Entry { fs::path path; bool directory; };
    std::vector<Entry> entries;
    std::map<fs::path, bool> paths;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat) || !stat.m_is_supported)
            throw VulException("Unsupported component ZIP entry at index " + std::to_string(i));
        const auto size = mz_zip_reader_get_filename(&zip, i, nullptr, 0);
        if (size < 2) throw VulException("Empty component ZIP entry name");
        std::string name(size, '\0');
        mz_zip_reader_get_filename(&zip, i, name.data(), size);
        name.pop_back();
        if (stat.m_is_directory && name.ends_with('/')) name.pop_back();
        auto path = relativeFile(name);
        const auto mode = (stat.m_external_attr >> 16) & 0170000;
        if (mode && mode != (stat.m_is_directory ? 0040000u : 0100000u))
            throw VulException("Unsupported file type in component ZIP: " + name);
        if (!paths.emplace(path, stat.m_is_directory).second)
            throw VulException("Duplicate component ZIP entry: " + name);
        entries.push_back({std::move(path), bool(stat.m_is_directory)});
    }
    for (const auto &entry : entries) {
        for (auto parent = entry.path.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            auto found = paths.find(parent);
            if (found != paths.end() && !found->second)
                throw VulException("Component ZIP entry has a file as parent: " + entry.path.string());
        }
    }

    auto temp_name = (fs::temp_directory_path() / "vulcomp-XXXXXX").string();
    if (!mkdtemp(temp_name.data())) throw VulException("Cannot create component extraction directory");
    std::shared_ptr<const fs::path> root(new fs::path(temp_name), [](const fs::path *path) {
        std::error_code error;
        fs::remove_all(*path, error);
        delete path;
    });
    for (mz_uint i = 0; i < entries.size(); ++i) {
        const auto &entry = entries[i];
        const auto target = *root / entry.path;
        if (entry.directory) {
            fs::create_directories(target);
        } else {
            fs::create_directories(target.parent_path());
            if (!mz_zip_reader_extract_to_file(&zip, i, target.string().c_str(), 0))
                throw VulException("Cannot extract component ZIP entry: " + entry.path.string());
        }
    }
    return root;
}

void requireFile(const fs::path &root, const fs::path &path) {
    if (!fs::is_regular_file(root / path))
        throw VulException("Missing component file: " + path.string());
}

fs::path readSource(const Json &backend, const fs::path &root, std::string_view extension) {
    auto source = relativeFile(backend.at("source").get<std::string>());
    if (source.extension() != extension)
        throw VulException("Invalid component entry extension: " + source.string());
    requireFile(root, source);
    return source;
}

Files discoverFiles(
    const fs::path &root, const fs::path &entry, std::string_view source_extension,
    std::initializer_list<std::string_view> header_extensions
) {
    Files files;
    for (const auto &item : fs::recursive_directory_iterator(root / entry.parent_path())) {
        if (!item.is_regular_file()) continue;
        auto path = item.path().lexically_relative(root);
        const auto extension = path.extension().string();
        if (extension == source_extension && path != entry) {
            files.sources.push_back(std::move(path));
        } else if (std::find(header_extensions.begin(), header_extensions.end(), extension) != header_extensions.end()) {
            files.headers.push_back(std::move(path));
        }
    }
    std::sort(files.sources.begin(), files.sources.end());
    std::sort(files.headers.begin(), files.headers.end());
    if (entry.extension() == source_extension) files.sources.push_back(entry);
    return files;
}

std::shared_ptr<const Package> readPackage(const fs::path &path, Extractions &extractions) {
    VulErrorContextGuard context("loading component " + path.string());
    Package package;
    package.origin = path;
    const bool directory = fs::is_directory(path);
    if (!directory && (!fs::is_regular_file(path) || path.extension() != ".vulcomp"))
        throw VulException("Expected a component directory or .vulcomp archive");
    package.root = path;
    if (!directory) {
        auto root = extract(path);
        package.root = *root;
        extractions.push_back(std::move(root));
    }
    for (const auto *name : {"manifest.json", "header.uh", "interface.vul"})
        requireFile(package.root, name);
    if (directory) {
        for (const auto &entry : fs::recursive_directory_iterator(path)) {
            relativeFile(entry.path().lexically_relative(path).generic_string());
            const auto status = entry.symlink_status();
            if (!fs::is_directory(status) && !fs::is_regular_file(status))
                throw VulException("Unsupported component file type: " + entry.path().string());
        }
    }

    try {
        std::ifstream stream(package.root / "manifest.json");
        const auto manifest = Json::parse(stream);
        const auto &version = manifest.at("format_version");
        if (!version.is_number_integer() || version != 1)
            throw VulException("Unsupported component format_version");
        package.module = manifest.at("module").get<std::string>();
        static const std::regex identifier("[A-Za-z_][A-Za-z0-9_]*");
        if (!std::regex_match(package.module, identifier))
            throw VulException("Invalid component module name: " + package.module);

        const auto &sim = manifest.at("simulation");
        const auto kind = sim.value("kind", std::string("vul-source"));
        if (kind == "cpp-source")
            throw VulException("Component cpp-source simulation has been retired; migrate to vul-source and provide a .vul implementation");
        if (kind != "vul-source") throw VulException("Unsupported component simulation kind: " + kind);
        package.simulation_source = readSource(sim, package.root, ".vul");
        if (package.simulation_source == "interface.vul")
            throw VulException("Component simulation source must be separate from interface.vul");
        package.simulation_cpp = discoverFiles(package.root, package.simulation_source, ".cpp", {".hpp"});
        if (manifest.contains("rtl")) {
            const auto rtl_source = readSource(manifest.at("rtl"), package.root, ".sv");
            package.rtl = discoverFiles(package.root, rtl_source, ".sv", {".svh", ".vh"});
        }
    } catch (const Json::exception &error) {
        throw VulException("Invalid component manifest.json: " + std::string(error.what()));
    }
    return std::make_shared<Package>(std::move(package));
}

void copyFile(const fs::path &source, const fs::path &target) {
    fs::create_directories(target.parent_path());
    fs::copy_file(source, target);
}

} // namespace

fs::path Package::outputPath() const {
    return fs::path("components") / module;
}

fs::path Package::simulationResourcePath(const std::string &resource) const {
    return outputPath() / relativeFile(resource);
}

fs::path Package::resolveSimulationHeader(const fs::path &module_source, const std::string &include) const {
    const fs::path target(include);
    if (!target.is_absolute()) {
        const auto local_dir = module_source.parent_path().lexically_relative(root);
        for (const auto &candidate : {(local_dir / target).lexically_normal(), target.lexically_normal()}) {
            if (std::find(simulation_cpp.headers.begin(), simulation_cpp.headers.end(), candidate) != simulation_cpp.headers.end())
                return outputPath() / candidate;
        }
    }
    throw VulException("Component C++ header '" + include + "' was not found in the simulation source tree");
}

void Package::copyFiles(const Files &files, const fs::path &output) const {
    VulErrorContextGuard context("copying component " + module);
    for (const auto *list : {&files.sources, &files.headers})
        for (const auto &file : *list)
            copyFile(root / file, output / outputPath() / file);
}

Index load(const Imports &imports, Extractions &extractions) {
    std::vector<fs::path> paths(imports.packages.begin(), imports.packages.end());
    for (const auto &library : imports.libraries) {
        if (!fs::is_directory(library))
            throw VulException("Component library is not a directory: " + library);
        std::vector<fs::path> children;
        for (const auto &entry : fs::directory_iterator(library)) {
            if ((entry.is_regular_file() && entry.path().extension() == ".vulcomp") ||
                (entry.is_directory() && fs::exists(entry.path() / "manifest.json")))
                children.push_back(entry.path());
        }
        std::sort(children.begin(), children.end());
        paths.insert(paths.end(), children.begin(), children.end());
    }
    Index result;
    std::set<fs::path> seen;
    for (auto path : paths) {
        path = path.lexically_normal();
        if (path.filename().empty()) path = path.parent_path();
        if (fs::is_symlink(fs::symlink_status(path)))
            throw VulException("Component package cannot be a symbolic link: " + path.string());
        std::error_code error;
        auto canonical = fs::canonical(path, error);
        if (error) throw VulException("Cannot resolve component path " + path.string() + ": " + error.message());
        path = std::move(canonical);
        if (!seen.insert(path).second) continue;
        auto package = readPackage(path, extractions);
        auto [existing, inserted] = result.emplace(package->module, package);
        if (!inserted)
            throw VulException("Duplicate component module " + package->module + ": " +
                existing->second->origin.string() + " and " + package->origin.string());
    }
    return result;
}

void validateOutputPath(const Index &packages, const fs::path &output) {
    if (packages.empty()) return;
    const auto resolved = fs::weakly_canonical(fs::absolute(output));
    const auto contains = [](const fs::path &parent, const fs::path &child) {
        return std::mismatch(parent.begin(), parent.end(), child.begin(), child.end()).first == parent.end();
    };
    for (const auto &[name, package] : packages) {
        if (contains(resolved, package->origin) ||
            (fs::is_directory(package->origin) && contains(package->origin, resolved)))
            throw VulException("Output directory overlaps component package " + name + ": " + package->origin.string());
    }
}

} // namespace vulcomponent
