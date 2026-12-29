#include "generator_detail.hpp"
#include "errormsg.hpp"
#include "toposort.hpp"
#include "vulir/emit_options.hpp"

#include <miniz/miniz.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <regex>
#include <set>

namespace vulcomponent {
namespace fs = std::filesystem;
namespace detail {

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

std::shared_ptr<const fs::path> temporaryDirectory(const fs::path &base) {
    auto temp_name = (fs::absolute(base) / "vulcomp-XXXXXX").string();
    if (!mkdtemp(temp_name.data())) throw VulException("Cannot create temporary directory in " + base.string());
    return {new fs::path(temp_name), [](const fs::path *path) {
        std::error_code error;
        // The CLI owns this optional per-invocation directory and discards
        // it after success. Leave the cache publication path unchanged.
        if (const char *workspace = std::getenv("VULCOMP_FAILURE_DIR"); workspace && *workspace) {
            auto saved = fs::path(workspace) / path->filename();
            fs::rename(*path,saved,error);
            if (error)
                fs::copy(*path,saved,fs::copy_options::recursive | fs::copy_options::skip_symlinks,error);
        }
        fs::remove_all(*path, error);
        delete path;
    }};
}
} // namespace detail
namespace {
using detail::relativeFile;
using detail::temporaryDirectory;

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

    auto root = temporaryDirectory(fs::temp_directory_path());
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
        throw VulException("E_DEPENDENCY: Missing component file: " + path.string());
}

fs::path readSource(const Json &backend, std::string_view extension) {
    auto source = relativeFile(backend.at("source").get<std::string>());
    if (source.extension() != extension)
        throw VulException("Invalid component entry extension: " + source.string());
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
            add(file, true);
        }
    } else if (impl.auto_discover && fs::is_directory(package.root / impl.source.parent_path())) {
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
        impl.id = label + "_" + std::to_string(result.size());
        impl.kind = sim ? "vul" : "sv";
        impl.metadata = std::make_shared<Metadata>(entry);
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
        impl.source = readSource(entry, sim ? ".vul" : ".sv");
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
    if (!mz_zip_reader_init_file(&zip, path.c_str(), 0))
        throw VulException("Cannot open component ZIP: " + path.string());
    const int index = mz_zip_reader_locate_file(&zip, "manifest.json", nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (index < 0) throw VulException("E_DEPENDENCY: Missing component file: manifest.json");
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

// Normalize source records from manifests and generator results alike.
// Explicit source order is meaningful for SystemVerilog package imports.
Implementation readArtifact(const Package &pkg, const Json &entry, const std::string &kind) {
    Implementation impl;
    impl.kind = kind;
    impl.metadata = std::make_shared<Metadata>(entry);
    impl.source = relativeFile(entry.at(entry.contains("entry") ? "entry" : "source").get<std::string>());
    const auto ext = impl.source.extension();
    if ((kind == "sv" && ext != ".sv") || (kind == "vul" && ext != ".vul") ||
        (kind == "cpp_model" && ext != ".hpp" && ext != ".h"))
        throw VulException("E_PROVIDER: invalid " + kind + " component entry: " + impl.source.string());

    std::set<fs::path> seen;
    std::set<std::string> modules{pkg.module};
    auto add = [&](const fs::path &path, const std::string &role) {
        if (!seen.insert(path).second) throw VulException("E_PROVIDER: duplicate file " + path.string());
        const auto ext = path.extension();
        if (role != "data" && role != "files" && role != "sources" && role != "headers" && role != "private_modules")
            throw VulException("E_PROVIDER: unknown resource role " + role);
        if ((role == "sources" && ext != (kind == "sv" ? ".sv" : ".cpp")) ||
            (role == "private_modules" && (kind != "vul" || ext != ".vul")) ||
            (role == "headers" && (kind == "sv" ? (ext != ".svh" && ext != ".vh")
                                                : (ext != ".h" && ext != ".hpp"))))
            throw VulException("E_PROVIDER: invalid " + role + " entry " + path.string());
        if (role == "data" || ext == ".mem" || ext == ".hex") {
            impl.files.support.push_back(path);
        } else if (kind == "vul" && ext == ".vul") {
            const auto name = path.stem().string();
            if (!std::regex_match(name, identifier) || !modules.insert(name).second ||
                    pkg.dependencies.contains(name))
                throw VulException("E_SYMBOL: conflicting private module " + path.string() + " in " + pkg.module);
            impl.private_modules.push_back(path);
        } else if (kind == "sv" ? ext == ".sv" : ext == ".cpp") {
            impl.files.sources.push_back(path);
        } else if (kind == "sv" ? (ext == ".svh" || ext == ".vh") : (ext == ".hpp" || ext == ".h")) {
            impl.files.support.push_back(path);
        } else {
            throw VulException("E_PROVIDER: invalid " + kind + " implementation file " + path.string());
        }
    };
    if (kind == "cpp_model") add(impl.source, "headers");
    else if (kind == "vul") seen.insert(impl.source);
    if (kind == "sv") {
        impl.rtl_module = entry.value("module", pkg.module);
        if (!std::regex_match(impl.rtl_module, identifier))
            throw VulException("E_SYMBOL: invalid RTL module name " + impl.rtl_module);
        if (entry.contains("port_shapes")) {
            const auto &shapes = entry.at("port_shapes");
            if (!shapes.is_object()) throw VulException("E_PROVIDER: port_shapes must be an object");
            for (const auto &[name,shape] : shapes.items()) {
                if (!std::regex_match(name,identifier) || !shape.is_object() ||
                    !shape.contains("input") || !shape.at("input").is_boolean())
                    throw VulException("E_PROVIDER: port_shapes requires a pin name and boolean input at " + name);
                for (const auto &[field,value] : shape.items()) {
                    if (field == "input" || field == "array") {
                        if (value.is_boolean()) continue;
                    } else if (field == "pin" || field == "enabled" || field == "width" || field == "count") {
                        if (value.is_string() && std::regex_match(value.get<std::string>(),identifier)) continue;
                    }
                    throw VulException("E_PROVIDER: invalid port_shapes." + name + "." + field);
                }
                if (shape.contains("count") != shape.value("array",false))
                    throw VulException("E_PROVIDER: array pins require count in port_shapes." + name);
            }
        }
        for (const auto &field : {"parameters", "ports"}) {
            if (!entry.contains(field)) continue;
            const auto &mapping = entry.at(field);
            if (!mapping.is_object()) throw VulException("E_PROVIDER: expected SV mapping object");
            for (const auto &[key, value] : mapping.items()) {
                auto text = value.is_number_integer() || value.is_boolean() ? value.dump() : value.get<std::string>();
                const bool port = std::string_view(field) == "ports";
                if (!std::regex_match(key, identifier) || text.empty() ||
                    (port && text != "1'b0" && text != "1'b1" && !std::regex_match(text, identifier)))
                    throw VulException("E_PROVIDER: invalid SV mapping " + key + " -> " + text);
                (port ? impl.ports : impl.parameters).emplace(key, text);
            }
        }
    }
    for (const std::string field : {"sources", "files", "private_modules", "headers", "data"}) {
        if (!entry.contains(field)) continue;
        const auto &list = entry.at(field);
        if (!list.is_array()) throw VulException("E_PROVIDER: " + field + " must be a list");
        for (const auto &item : list) {
            if (item.is_object() && field == "files")
                add(relativeFile(item.at("path").get<std::string>()), item.at("role").get<std::string>());
            else
                add(relativeFile(item.get<std::string>()), field);
        }
        if (kind == "sv" && field == "sources" && !seen.contains(impl.source))
            throw VulException("E_PROVIDER: sources must include SV entry exactly once");
    }
    if (kind == "sv" && !seen.contains(impl.source)) add(impl.source, "sources");
    return impl;
}

// Dynamic interfaces expose the same declaration grammar as native VUL. Keep
// this syntactic conversion deliberately independent of argument evaluation.
std::string parameterText(const Json &schema) {
    if (!schema.is_array()) throw VulException("E_ARG: interface.parameters must be a list");
    std::string text;
    for (const auto &param : schema) {
        const auto name = param.at("name").get<std::string>();
        const auto kind = param.at("kind").get<std::string>();
        if (!std::regex_match(name, identifier)) throw VulException("E_ARG: invalid parameter name " + name);
        if (kind == "int") text += "PARAMETER(";
        else if (kind == "bool") text += "BOOL_PARAMETER(";
        else if (kind == "option") text += "OPTION_PARAMETER(";
        else if (kind == "type") text += "TYPE_PARAMETER(";
        else throw VulException("E_ARG: unsupported dynamic parameter kind " + kind);
        text += name;
        if (param.contains("default")) {
            const auto &value = param.at("default");
            const auto literal = value.is_string() ? value.get<std::string>() : value.dump();
            if (literal.find_first_of("{};\n\r#") != std::string::npos)
                throw VulException("E_ARG: invalid parameter default for " + name);
            text += ", " + literal;
        }
        if (kind == "option") {
            for (const auto &choice : param.at("options")) {
                const auto item = choice.get<std::string>();
                if (!std::regex_match(item, identifier)) throw VulException("E_ARG: invalid option " + item);
                text += ", " + item;
            }
        }
        text += ");\n";
    }
    return text;
}

void readProviders(Package &pkg, const Json &manifest, Extractions &extractions) {
    pkg.version = manifest.at("version").get<std::string>();
    const auto &interface = manifest.at("interface");
    if (interface.is_object()) {
        if (interface.size() != 2 || !interface.contains("parameters") || !interface.contains("describe"))
            throw VulException("E_INTERFACE: dynamic interface requires parameters and describe");
        relativeFile(interface.at("describe").get<std::string>());
        pkg.dynamic_interface = true;
        auto schema = temporaryDirectory(fs::temp_directory_path());
        pkg.interface_file = *schema / "parameters.vul";
        std::ofstream out(pkg.interface_file);
        if (!(out << parameterText(interface.at("parameters"))))
            throw VulException("E_INTERFACE: cannot store parameter declarations");
        extractions.push_back(std::move(schema));
    } else {
        pkg.interface_file = relativeFile(interface.get<std::string>());
        if (pkg.interface_file.extension() != ".vul")
            throw VulException("E_INTERFACE: interface must be a .vul file");
    }
    if (manifest.contains("interface_headers")) {
        const auto &headers = manifest.at("interface_headers");
        if (!headers.is_array()) throw VulException("E_INTERFACE: interface_headers must be an array");
        std::set<fs::path> seen;
        for (const auto &header : headers) {
            auto path = relativeFile(header.get<std::string>());
            if (path.extension() != ".uh" || !seen.insert(path).second)
                throw VulException("E_INTERFACE: invalid or duplicate interface header " + path.string());
            pkg.interface_headers.push_back(std::move(path));
        }
    }
    if (manifest.contains("dependencies")) {
        const auto &deps = manifest.at("dependencies");
        if (!deps.is_object()) throw VulException("E_DEPENDENCY: expected dependencies object");
        for (const auto &[name, dep] : deps.items()) {
            Dependency record{dep.at("module").get<std::string>(), dep.at("version").get<std::string>(),
                              dep.value("digest", "")};
            if (!std::regex_match(name, identifier) || name == pkg.module ||
                !std::regex_match(record.module, identifier) || record.version.empty())
                throw VulException("E_DEPENDENCY: invalid dependency " + name + " in " + pkg.module);
            pkg.dependencies.emplace(name, std::move(record));
        }
    }
    Json rules = Json::array();
    if (manifest.contains("implementations")) {
        if (manifest.contains("sim") || manifest.contains("rtl"))
            throw VulException("E_PROVIDER: cannot mix sim/rtl with implementations");
        rules = manifest.at("implementations");
        if (!rules.is_array()) throw VulException("E_PROVIDER: expected implementations array");
    } else {
        for (const std::string name : {"sim", "rtl"})
            if (manifest.contains(name))
                rules.push_back({{"id", name}, {"kind", name == "sim" ? "vul" : "sv"},
                                {"backend", {name}}, {"source", manifest.at(name)}});
    }
    std::set<std::string> ids;
    for (const auto &rule : rules) {
        const auto id = rule.at("id").get<std::string>();
        if (id.empty() || !ids.insert(id).second) throw VulException("E_PROVIDER: invalid or duplicate id " + id);
        VulErrorContextGuard context("provider " + pkg.module + "::" + id);
        const auto &backends = rule.at("backend");
        if (!backends.is_array() || backends.empty())
            throw VulException("E_PROVIDER: backend must be a nonempty array");
        std::set<std::string> targets;
        for (const auto &item : backends) {
            auto target = item.get<std::string>();
            if ((target != "sim" && target != "rtl") || !targets.insert(target).second)
                throw VulException("E_PROVIDER: unknown or duplicate backend " + target);
        }
        const auto kind = rule.at("kind").get<std::string>();
        auto compatible = [&](const std::string &output, const std::string &target) {
            return output == "vul" || (target == "rtl" ? output == "sv" : output == "cpp_model");
        };
        Implementation impl;
        if (kind == "generator") {
            impl.kind = kind;
            impl.source = relativeFile(rule.at("source").get<std::string>());
            impl.metadata = std::make_shared<Metadata>(rule);
            const auto &outputs = rule.at("produces");
            if (!outputs.is_array() || outputs.empty())
                throw VulException("E_PROVIDER: generator produces must be a nonempty array");
            std::set<std::string> supported;
            for (const auto &entry : outputs) {
                const auto output = entry.get<std::string>();
                bool found = false;
                for (const auto &target : targets) {
                    if (!compatible(output, target)) continue;
                    found = true;
                    supported.insert(target);
                }
                if (!found) throw VulException("E_PROVIDER: invalid output kind " + output);
            }
            if (targets != supported) throw VulException("E_PROVIDER: missing output kind for backend");
        } else {
            for (const auto &target : targets)
                if (!compatible(kind, target))
                    throw VulException("E_PROVIDER: unsupported " + kind + " for " + target);
            impl = readArtifact(pkg, rule, kind);
            if (impl.source == pkg.interface_file)
                throw VulException("E_INTERFACE: implementation and interface must be separate files");
        }
        impl.id = id;
        impl.when_expr = rule.value("when", "");
        if (rule.contains("when") && impl.when_expr.empty()) throw VulException("E_PROVIDER: empty condition");
        if (targets.contains("sim")) pkg.simulation.push_back(impl);
        if (targets.contains("rtl")) pkg.rtl.push_back(impl);
    }
}

std::shared_ptr<Package> readPackage(const fs::path &path, Extractions &extractions, const fs::path &cache) {
    VulErrorContextGuard context("loading component " + path.string());
    Package package;
    package.origin = path;
    if (fs::is_regular_file(path) && path.extension() == ".vul") {
        package.root = path.parent_path();
        package.module = path.stem().string();
        package.version = "1.0.0";
        package.single_file = true;
        package.interface_file = path.filename();
        package.digest = package.closure_digest = detail::treeDigest(path);
        package.metadata = std::make_shared<Metadata>(Json::object());
        Implementation impl;
        impl.id = "native";
        impl.kind = "vul";
        impl.source = path.filename();
        impl.metadata = std::make_shared<Metadata>(Json::object());
        package.simulation.push_back(impl);
        package.rtl.push_back(impl);
        return std::make_shared<Package>(std::move(package));
    }
    package.root = path;
    if (!fs::is_directory(path)) {
        package.archive_digest = detail::treeDigest(path);
        auto root = extract(path);
        package.root = *root;
        extractions.push_back(std::move(root));
    }
    package.digest = package.closure_digest = detail::treeDigest(package.root, cache, true);
    requireFile(package.root, "manifest.json");
    try {
        auto manifest = readManifest(package.root);
        package.module = manifestModule(manifest);
        detail::checkManifestFields(manifest);
        if (manifest.contains("simulation")) {
            // Original format 1. Keep the original implicit header and resource
            // discovery rules confined to this spelling of the manifest.
            if (manifest.contains("implementations") || manifest.contains("sim"))
                throw VulException("E_PROVIDER: cannot mix legacy simulation and implementations/sim");
            package.legacy = true;
            package.version = manifest.value("version", "1.0.0");
            package.interface_file = "interface.vul";
            package.interface_headers = {"header.uh"};
            package.simulation = readImplementations(package, manifest.at("simulation"), true);
            if (manifest.contains("rtl"))
                package.rtl = readImplementations(package, manifest.at("rtl"), false);
        } else {
            readProviders(package, manifest, extractions);
        }
        if (package.version.empty()) throw VulException("E_DEPENDENCY: expected a nonempty package version");
        for (const auto &header : package.interface_headers) requireFile(package.root, header);
        requireFile(package.root, package.interface_file);
        package.metadata = std::make_shared<Metadata>(std::move(manifest));
    } catch (const Json::exception &error) {
        throw VulException("E_PROVIDER: invalid component manifest.json: " + std::string(error.what()));
    }
    return std::make_shared<Package>(std::move(package));
}

void copyFile(const fs::path &source, const fs::path &target) {
    fs::create_directories(target.parent_path());
    fs::copy_file(source, target);
}

} // namespace

Implementation detail::artifact(const Package &pkg, const Json &entry, const std::string &kind) {
    return readArtifact(pkg, entry, kind);
}

bool Condition::matches(std::int64_t actual) const {
    if (op == "==") return actual == value;
    if (op == "!=") return actual != value;
    if (op == "<") return actual < value;
    if (op == "<=") return actual <= value;
    if (op == ">") return actual > value;
    return actual >= value;
}

void validateImplementation(const Package &package, const Implementation &impl) {
    VulErrorContextGuard context("E_PROVIDER: checking component " + package.module + " rule " + impl.id);
    requireFile(package.root, impl.source);
    for (const auto *list : {&impl.private_modules, &impl.files.support, &impl.files.sources})
        for (const auto &file : *list) requireFile(package.root, file);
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
    return fs::path("components") / (artifact_key.empty() ? module : module + "_g" + artifact_key);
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
    const auto destination = vulir::outputPath(output, outputPath());
    if (!artifact_key.empty() && !simulation.empty() && simulation.front().kind == "cpp_model") {
        for (const auto *list : {&files.sources, &files.support})
            for (const auto &file : *list) vulir::outputPath(destination, file);
        return detail::copyGeneratedModel(*this, files, destination);
    }
    for (const auto *list : {&files.sources, &files.support})
        for (const auto &file : *list)
            copyFile(root / file, vulir::outputPath(destination, file));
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
            if (path.extension() == ".vul" && fs::is_regular_file(path)) {
                name = path.stem().string();
                if (!std::regex_match(name, identifier))
                    throw VulException("Invalid component module name: " + name);
            } else {
                const auto manifest = readManifest(path);
                name = manifestModule(manifest);
                if (!explicit_package && !manifest.contains("interface")) {
                    if (!declaresSources(manifest.at("simulation"))) return;
                    if (manifest.contains("rtl") && !declaresSources(manifest.at("rtl"))) return;
                }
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

    for (size_t i = 0; i < packages.size(); ++i) {
        slots.emplace("component." + std::to_string(i), "component");
        add(direct, packages[i], true);
    }
    for (size_t i = 0; i < libraries.size(); ++i) {
        slots.emplace("library." + std::to_string(i), "library");
        const auto &library = libraries[i];
        if (!fs::is_directory(library))
            throw VulException("Component library is not a directory: " + library);
        VulErrorContextGuard context("indexing component library " + library);
        Group local;
        const bool single = fs::is_regular_file(fs::symlink_status(fs::path(library) / "vul-library.json"));
        for (auto it = fs::recursive_directory_iterator(library); it != fs::recursive_directory_iterator(); ++it) {
            const auto &entry = *it;
            if (entry.is_symlink()) continue;
            if (entry.is_directory()) {
                if (fs::is_regular_file(fs::symlink_status(entry.path() / "manifest.json"))) {
                    it.disable_recursion_pending();
                    add(local, entry.path(), false);
                }
            } else if ((entry.path().extension() == ".vulcomp" ||
                        (single && entry.path().extension() == ".vul")) && entry.is_regular_file()) {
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
    auto package = readPackage(paths.front(), extractions, options.cache);
    if (package->module != module)
        throw VulException("Component module name changed after indexing: " + paths.front().string());
    return package;
}

void Imports::loadClosure(const std::string &name, Index &packages, Extractions &extractions) const {
    std::vector<std::string> chain;
    auto visit = [&](auto &&self, const std::string &module) -> void {
        if (packages.contains(module)) return;
        std::string path;
        for (const auto &node : chain) path += node + " -> ";
        path += module;
        if (std::find(chain.begin(), chain.end(), module) != chain.end())
            throw VulException("E_CYCLE: recursive component dependency " + path);
        if (!candidates.contains(module))
            throw VulException("E_DEPENDENCY: missing component " + path);
        VulErrorContextGuard guard("resolving " + path);
        auto pkg = std::make_shared<Package>(*load(module, extractions));
        chain.push_back(module);
        Json closure{{"self", pkg->digest}};
        for (const auto &[alias, dep] : pkg->dependencies) {
            self(self, dep.module);
            const auto &resolved = *packages.at(dep.module);
            if (dep.version != resolved.version || (!dep.digest.empty() && dep.digest != resolved.digest))
                throw VulException("E_DEPENDENCY: " + path + " -> " + alias + " expected " + dep.module + " " +
                    dep.version + " " + dep.digest + ", selected " + resolved.version + " " + resolved.digest +
                    " from " + resolved.origin.string());
            closure["dependencies"][alias] = resolved.closure_digest;
        }
        if (!pkg->dependencies.empty()) pkg->closure_digest = digest(closure.dump());
        packages.emplace(module, std::move(pkg));
        chain.pop_back();
    };
    visit(visit, name);
}

void Imports::validateTop(const fs::path &top) const {
    // A package can ship standalone examples. Only its simulation entry
    // points and private modules are forbidden as a project top.
    const auto file = fs::canonical(top);
    for (auto dir = file.parent_path(); dir != dir.root_path(); dir = dir.parent_path()) {
        if (!directories.contains(dir)) continue;
        const auto manifest = readManifest(dir);
        if (!manifest.contains("simulation")) {
            const std::string relative = file.lexically_relative(dir).generic_string();
            if (manifest.value("sim", "") == relative)
                throw VulException("Component simulation source cannot be used as the project top: " + top.string());
            if (manifest.contains("implementations"))
                for (const auto &impl : manifest.at("implementations")) {
                    bool listed = impl.value("source", "") == relative;
                    for (const char *field : {"files", "private_modules"}) {
                        if (!impl.contains(field)) continue;
                        for (const auto &entry : impl.at(field))
                            listed |= entry == relative || (entry.is_object() && entry.value("path","") == relative);
                    }
                    if (listed)
                        throw VulException("Component simulation source cannot be used as the project top: " + top.string());
                }
            continue;
        }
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
