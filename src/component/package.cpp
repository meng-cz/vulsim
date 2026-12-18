#include "package.hpp"
#include "errormsg.hpp"
#include "toposort.hpp"

#include <json/json.hpp>
#include <miniz/miniz.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <limits>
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
    if (!mz_zip_reader_init_file(&zip, file.c_str(), 0))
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
            if (!mz_zip_reader_extract_to_file(&zip, i, target.c_str(), 0))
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

const std::regex identifier("[A-Za-z_][A-Za-z0-9_]*");

Condition readCondition(const Json &item) {
    if (!item.is_object() || item.size() != 3 || !item.contains("parameter") ||
        !item.contains("op") || !item.contains("value"))
        throw VulException("Expected component condition with parameter, op and value");
    const auto op = item.at("op").get<std::string>();
    if (op != "==" && op != "!=" && op != "<" && op != "<=" && op != ">" && op != ">=")
        throw VulException("Invalid component comparison operator: " + op);
    const auto &value = item.at("value");
    if (!value.is_number_integer() || (value.is_number_unsigned() &&
        value.get<std::uint64_t>() > std::numeric_limits<std::int64_t>::max()))
        throw VulException("Component comparison value must be a signed 64-bit integer");
    return {item.at("parameter").get<std::string>(), op, value.get<std::int64_t>()};
}

void readFiles(const Package &package, const Json &entry, Implementation &impl) {
    const bool sim = impl.rtl_module.empty();
    auto add = [&](const fs::path &file, bool explicit_file) {
        const auto ext = file.extension();
        if (sim && ext == ".vul" && file != "interface.vul" && file.stem() != package.module)
            impl.private_modules.push_back(file);
        else if (sim ? ext == ".cpp" : ext == ".sv")
            impl.files.sources.push_back(file);
        else if ((sim ? ext == ".hpp" : (ext == ".svh" || ext == ".vh")) ||
                 (explicit_file && (ext == ".hex" || ext == ".mem")))
            impl.files.support.push_back(file);
        else if (explicit_file)
            throw VulException("Invalid component implementation file: " + file.string());
    };
    if (entry.contains("files")) {
        const auto &files = entry.at("files");
        if (!files.is_array()) throw VulException("Component files must be an array");
        std::set<fs::path> seen{impl.source};
        for (const auto &item : files) {
            auto file = relativeFile(item.get<std::string>());
            if (!seen.insert(file).second) throw VulException("Duplicate component file: " + file.string());
            requireFile(package.root, file);
            add(file, true);
        }
    } else if (impl.auto_discover) {
        // Preserve recursive discovery for original single-entry manifests.
        for (const auto &item : fs::recursive_directory_iterator(package.root / impl.source.parent_path())) {
            if (!item.is_regular_file()) continue;
            auto file = item.path().lexically_relative(package.root);
            if (file != impl.source) add(file, false);
        }
        for (auto *list : {&impl.files.sources, &impl.files.support, &impl.private_modules})
            std::sort(list->begin(), list->end());
    }
    if (!sim) impl.files.sources.push_back(impl.source);
}

std::vector<Implementation> readImplementations(const Package &package, const Json &backend, bool sim) {
    std::vector<Implementation> result;
    const std::string label = sim ? "simulation" : "rtl";
    auto read = [&](const Json &entry) {
        VulErrorContextGuard context("reading " + label + " implementation " + std::to_string(result.size()));
        if (!entry.is_object()) throw VulException("Expected component implementation object");
        if (!result.empty() && result.back().when.empty())
            throw VulException("Unconditional component implementation must be last");
        for (const auto &[key, value] : entry.items()) {
            if (key != "when" && key != "source" && key != "files" && key != (sim ? "kind" : "module"))
                throw VulException("Unknown component implementation field: " + key);
        }
        Implementation impl;
        if (entry.contains("when")) {
            const auto &when = entry.at("when");
            if (!when.is_array() || when.empty()) throw VulException("Component when must be a non-empty array");
            for (const auto &item : when) impl.when.push_back(readCondition(item));
        }
        if (sim) {
            const auto kind = entry.value("kind", std::string("vul-source"));
            if (kind == "cpp-source")
                throw VulException("Component cpp-source simulation has been retired; migrate to vul-source and provide a .vul implementation");
            if (kind != "vul-source") throw VulException("Unsupported component simulation kind: " + kind);
        } else {
            impl.rtl_module = entry.value("module", package.module);
            if (!std::regex_match(impl.rtl_module, identifier))
                throw VulException("Invalid component RTL module name: " + impl.rtl_module);
        }
        impl.source = readSource(entry, package.root, sim ? ".vul" : ".sv");
        if (impl.source == "interface.vul")
            throw VulException("Component simulation source must be separate from interface.vul");
        impl.auto_discover = !backend.is_array() && !entry.contains("files");
        readFiles(package, entry, impl);
        result.push_back(std::move(impl));
    };
    if (backend.is_array()) {
        if (backend.empty()) throw VulException("Empty component " + label + " implementation list");
        for (const auto &entry : backend) read(entry);
    } else read(backend);
    return result;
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
        if (!std::regex_match(package.module, identifier))
            throw VulException("Invalid component module name: " + package.module);
        package.simulation = readImplementations(package, manifest.at("simulation"), true);
        if (manifest.contains("rtl"))
            package.rtl = readImplementations(package, manifest.at("rtl"), false);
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

bool Condition::matches(std::int64_t actual) const {
    if (op == "==") return actual == value;
    if (op == "!=") return actual != value;
    if (op == "<") return actual < value;
    if (op == "<=") return actual <= value;
    if (op == ">") return actual > value;
    return actual >= value;
}

const Implementation &Package::select(bool for_simulation, const std::map<std::string, std::int64_t> &parameters,
                                      const std::string &instance) const {
    if (!for_simulation && rtl.empty())
        throw VulException("Component " + module + " has no RTL implementation at " + instance);
    for (const auto &impl : for_simulation ? simulation : rtl) {
        if (std::all_of(impl.when.begin(), impl.when.end(), [&](const auto &condition) {
                return condition.matches(parameters.at(condition.parameter));
            })) return impl;
    }
    std::string values;
    for (const auto &[name, value] : parameters) {
        if (!values.empty()) values += ", ";
        values += name + "=" + std::to_string(value);
    }
    throw VulException("Component " + module + " has no matching " + (for_simulation ? "simulation" : "RTL") +
                       " implementation at " + instance + " (" + values + ")");
}

Files Package::selectedFiles(const std::set<const Implementation *> &used) const {
    Files files;
    std::set<fs::path> support;
    std::unordered_set<std::string> sources;
    std::unordered_map<std::string, std::unordered_set<std::string>> before;
    for (const auto *backend : {&simulation, &rtl}) {
        for (const auto &impl : *backend) {
            if (!used.contains(&impl)) continue;
            support.insert(impl.files.support.begin(), impl.files.support.end());
            std::string previous;
            for (const auto &path : impl.files.sources) {
                auto file = path.generic_string();
                if (sources.insert(file).second) files.sources.push_back(path);
                // Shared SV files must satisfy the order of every selected list.
                if (backend == &rtl && !previous.empty()) before[previous].insert(file);
                previous = std::move(file);
            }
        }
    }
    files.support.assign(support.begin(), support.end());
    if (!before.empty() && used.size() > 1) {
        std::vector<std::string> cycle;
        auto ordered = topologicalSort(sources, before, cycle);
        if (!ordered) throw VulException("Conflicting RTL file order in component " + module + ": " + cycle.front());
        files.sources.assign(ordered->begin(), ordered->end());
    }
    return files;
}

fs::path Package::outputPath() const {
    return fs::path("components") / module;
}

fs::path Package::simulationResourcePath(const std::string &resource) const {
    return outputPath() / relativeFile(resource);
}

fs::path Selection::resolveSimulationFile(const fs::path &module_source, const std::string &name) const {
    const fs::path target(name);
    if (!target.is_absolute()) {
        const auto local_dir = module_source.parent_path().lexically_relative(package->root);
        const auto &support = implementation.files.support;
        for (const auto &candidate : {(local_dir / target).lexically_normal(), target.lexically_normal()}) {
            if (std::find(support.begin(), support.end(), candidate) != support.end())
                return candidate;
        }
    }
    throw VulException("Component file '" + name + "' was not found in the simulation source tree for " +
                       implementation.source.string());
}

void Package::copyFiles(const Files &files, const fs::path &output) const {
    VulErrorContextGuard context("copying component " + module);
    for (const auto *list : {&files.sources, &files.support})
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
