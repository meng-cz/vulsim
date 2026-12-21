#include "package.hpp"
#include "errormsg.hpp"
#include "toposort.hpp"

#include <json/json.hpp>
#include <miniz/miniz.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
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

std::string manifestModule(const Json &manifest) {
    const auto &version = manifest.at("format_version");
    if (!version.is_number_integer() || version != 1)
        throw VulException("Unsupported component format_version");
    auto name = manifest.at("module").get<std::string>();
    if (!std::regex_match(name, identifier))
        throw VulException("Invalid component module name: " + name);
    return name;
}

// Check the required shape without resolving sources, file lists or conditions.
bool declaresSources(const Json &backend) {
    const auto has_source = [](const Json &impl) {
        const auto source = impl.find("source");
        return source != impl.end() && source->is_string() && !source->get_ref<const std::string &>().empty();
    };
    if (!backend.is_array()) return has_source(backend);
    return !backend.empty() && std::all_of(backend.begin(), backend.end(), has_source);
}

bool containsPath(const fs::path &parent, const fs::path &child) {
    return std::mismatch(parent.begin(), parent.end(), child.begin(), child.end()).first == parent.end();
}

// Inspect just the manifest. In particular, don't unpack a library of ZIPs
// into temporary directories to discover their names.
Json readManifest(const fs::path &path) {
    if (fs::is_directory(path)) {
        std::ifstream stream(path / "manifest.json");
        return Json::parse(stream);
    }
    if (!fs::is_regular_file(path) || path.extension() != ".vulcomp")
        throw VulException("Expected a component directory or .vulcomp archive");
    ZipReader archive;
    auto &zip = archive.zip;
    if (!mz_zip_reader_init_file(&zip, path.string().c_str(), 0))
        throw VulException("Cannot open component ZIP: " + path.string());
    const int index = mz_zip_reader_locate_file(&zip, "manifest.json", nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (index < 0) throw VulException("Missing component file: manifest.json");
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
        if (i == static_cast<mz_uint>(index)) continue;
        char name[sizeof("manifest.json") + 1];
        mz_zip_reader_get_filename(&zip, i, name, sizeof(name));
        if (std::string_view(name) == "manifest.json")
            throw VulException("Duplicate component ZIP entry: manifest.json");
    }
    size_t size = 0;
    std::unique_ptr<void, decltype(&mz_free)> data(
        mz_zip_reader_extract_to_heap(&zip, index, &size, 0), mz_free);
    if (!data) throw VulException("Cannot extract component ZIP entry: manifest.json");
    return Json::parse(std::string_view(static_cast<const char *>(data.get()), size));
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
        const auto manifest = readManifest(package.root);
        package.module = manifestModule(manifest);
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

Imports::Imports(const std::vector<std::string> &packages, const std::vector<std::string> &libraries) {
    using Group = std::map<std::string, fs::path>;
    Group direct;
    auto add = [&](Group &group, fs::path path, bool explicit_package) {
        path = path.lexically_normal();
        if (path.filename().empty()) path = path.parent_path();
        if (fs::is_symlink(fs::symlink_status(path)))
            throw VulException("Component package cannot be a symbolic link: " + path.string());
        std::error_code error;
        auto canonical = fs::canonical(path, error);
        if (error) throw VulException("Cannot resolve component path " + path.string() + ": " + error.message());
        path = std::move(canonical);
        VulErrorContextGuard context("indexing component " + path.string());
        std::string name;
        try {
            const auto manifest = readManifest(path);
            name = manifestModule(manifest);
            if (!explicit_package) {
                if (!declaresSources(manifest.at("simulation"))) return;
                if (manifest.contains("rtl") && !declaresSources(manifest.at("rtl"))) return;
            }
        } catch (const Json::exception &e) {
            if (!explicit_package) return;
            throw VulException("Invalid component manifest.json: " + std::string(e.what()));
        } catch (const VulException &) {
            if (!explicit_package) return;
            throw;
        }
        // Check each library independently, including paths already seen in
        // earlier libraries (the search roots may overlap).
        auto [existing, inserted] = group.emplace(name, path);
        if (!inserted && existing->second != path)
            throw VulException("Duplicate component module " + name + ": " +
                existing->second.string() + " and " + path.string());
        auto &paths = candidates[name];
        if (std::find(paths.begin(), paths.end(), path) != paths.end()) return;
        if (!paths.empty() && direct.contains(name))
            throw VulException("Duplicate component module " + name + ": " +
                paths.front().string() + " and " + path.string());
        paths.push_back(path);
        if (fs::is_directory(path)) directories.insert(path);
    };

    for (const auto &path : packages) add(direct, path, true);
    for (const auto &library : libraries) {
        if (!fs::is_directory(library))
            throw VulException("Component library is not a directory: " + library);
        VulErrorContextGuard context("indexing component library " + library);
        Group local;
        for (const auto &entry : fs::recursive_directory_iterator(library)) {
            if (entry.is_symlink()) continue;
            if (entry.is_directory()) {
                if (fs::is_regular_file(fs::symlink_status(entry.path() / "manifest.json")))
                    add(local, entry.path(), false);
            } else if (entry.path().extension() == ".vulcomp" && entry.is_regular_file()) {
                add(local, entry.path(), false);
            }
        }
    }
}

std::shared_ptr<const Package> Imports::load(const std::string &module, Extractions &extractions) const {
    const auto &paths = candidates.at(module);
    if (paths.size() > 1) {
        std::cerr << "Warning: component module " << module << " found in multiple libraries; using "
                  << paths.front().string() << " (first in argument order), ignoring";
        for (size_t i = 1; i < paths.size(); ++i) std::cerr << " " << paths[i].string();
        std::cerr << '\n';
    }
    auto package = readPackage(paths.front(), extractions);
    if (package->module != module)
        throw VulException("Component module name changed after indexing: " + paths.front().string());
    return package;
}

void Imports::validateTop(const fs::path &top) const {
    // A package can ship standalone examples. Only its simulation entry
    // points and private modules are forbidden as a project top.
    const auto file = fs::canonical(top);
    for (auto dir = file.parent_path(); dir != dir.root_path(); dir = dir.parent_path()) {
        if (!directories.contains(dir)) continue;
        const auto manifest = readManifest(dir);
        const auto &sim = manifest.at("simulation");
        const auto module = manifestModule(manifest);
        const auto relative = file.lexically_relative(dir);
        const auto is_source = [&](const Json &impl) {
            const fs::path source = impl.at("source").get<std::string>();
            if (relative == source) return true;
            if (relative == "interface.vul" || relative.stem() == module) return false;
            if (impl.contains("files")) {
                const auto &files = impl.at("files");
                return std::find(files.begin(), files.end(), relative.generic_string()) != files.end();
            }
            // Only the single-object form implicitly discovers private modules.
            return !sim.is_array() && containsPath(source.parent_path(), relative);
        };
        if (sim.is_array() ? std::any_of(sim.begin(), sim.end(), is_source) : is_source(sim))
            throw VulException("Component simulation source cannot be used as the project top: " + top.string());
    }
}

void Imports::validateOutputPath(const fs::path &output) const {
    if (candidates.empty()) return;
    const auto resolved = fs::weakly_canonical(fs::absolute(output));
    for (const auto &[name, paths] : candidates) {
        for (const auto &origin : paths) {
            if (containsPath(resolved, origin) || (directories.contains(origin) && containsPath(origin, resolved)))
                throw VulException("Output directory overlaps component package " + name + ": " + origin.string());
        }
    }
}

} // namespace vulcomponent
