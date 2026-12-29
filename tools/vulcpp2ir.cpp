#include "vulcpp/convert.hpp"
#include "vulir/draft.hpp"
#include "vulir/unit_binding.hpp"
#include <json/json.hpp>

#include <array>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <sys/wait.h>

#include <cerrno>
#include <cstdlib>
#include <iostream>
#include <system_error>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using std::string;
using vulir::FileRole;

constexpr auto usage =
    "Usage: vulcpp2ir --unit FILE [--role module|interface|header|harness] -o FILE\n"
    "       vulcpp2ir --unit FILE --role header|interface|preview|module|implementation\n"
    "                 --package PKG --unit-name NAME --logical-path PATH --binding-out FILE\n"
    "                 [--implementation ID] [--semantic-key KEY] -o FILE\n"
    "       vulcpp2ir [-m MAIN.utb] [-t TOP.vul] [-p PROJECT] -o FILE\n"
    "Project mode requires --main or --top. --project overrides the search directory.\n"
    "Unit mode infers the role by extension and treats interface.vul as an interface.\n"
    "Use -o/--out for the destination VULIR-Draft v2 JSON file.\n"
    "Code uses vulcpp (plain) or vulcppb64 (Base64 for text containing CR or LF).\n";

struct Options {
    string unit, main, top, project, output;
    string package, name, logical, binding, implementation, semanticKey;
    std::optional<FileRole> role;
};

Options parse(int argc, char **argv) {
    Options opts;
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
        if (arg == "--unit") assign(opts.unit);
        else if (arg == "-m" || arg == "--main") assign(opts.main);
        else if (arg == "-t" || arg == "--top") assign(opts.top);
        else if (arg == "-p" || arg == "--project") assign(opts.project);
        else if (arg == "-o" || arg == "--out") assign(opts.output);
        else if (arg == "--package") assign(opts.package);
        else if (arg == "--unit-name") assign(opts.name);
        else if (arg == "--logical-path") assign(opts.logical);
        else if (arg == "--binding-out") assign(opts.binding);
        else if (arg == "--implementation") assign(opts.implementation);
        else if (arg == "--semantic-key") assign(opts.semanticKey);
        else if (arg == "--role") {
            if (opts.role) throw std::invalid_argument("Duplicate option --role");
            const auto role = value();
            opts.role = role == "harness" ? FileRole::Harness : vulir::binding::parseRole(role);
        } else throw std::invalid_argument("Unknown option " + arg);
    }
    if (opts.output.empty()) throw std::invalid_argument("Missing -o/--out");
    if (!opts.binding.empty() || !opts.package.empty() || !opts.name.empty() || !opts.logical.empty() ||
        !opts.implementation.empty() || !opts.semanticKey.empty() ||
        opts.role == FileRole::Preview || opts.role == FileRole::Implementation) {
        if (opts.binding.empty() || opts.package.empty() || opts.name.empty() || opts.logical.empty() ||
            opts.unit.empty() || !opts.role)
            throw std::invalid_argument("Package export requires --unit, --role, --package, --unit-name, "
                                        "--logical-path and --binding-out");
    }
    if (opts.unit.empty()) {
        if (opts.role) throw std::invalid_argument("--role requires --unit");
        if (opts.main.empty() && opts.top.empty())
            throw std::invalid_argument("Specify --unit, -m or -t");
    } else if (!opts.main.empty() || !opts.top.empty() || !opts.project.empty()) {
        throw std::invalid_argument("--unit cannot be combined with -m, -t or -p");
    }
    return opts;
}

// Keep each closed temporary file on its destination filesystem.
string stage(const fs::path &path, const string &bytes) {
    auto temp = (path.parent_path() / ".vulcpp2ir-XXXXXX").string();
    int fd = ::mkstemp(temp.data());
    if (fd < 0) throw fs::filesystem_error("Cannot create output", path, {errno, std::generic_category()});
    try {
        size_t offset = 0;
        while (offset < bytes.size()) {
            auto n = ::write(fd, bytes.data() + offset, bytes.size() - offset);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw fs::filesystem_error("Cannot write output", path, {errno, std::generic_category()});
            offset += n;
        }
        const int result = ::close(fd);
        fd = -1;
        if (result != 0) throw fs::filesystem_error("Cannot close output", path, {errno, std::generic_category()});
        return temp;
    } catch (...) {
        if (fd >= 0) ::close(fd);
        ::unlink(temp.c_str());
        throw;
    }
}

struct StagedFile {
    fs::path destination;
    string temp;

    StagedFile(const fs::path &path, const string &bytes) : destination(path), temp(stage(path,bytes)) {}
    StagedFile(const StagedFile &) = delete;
    ~StagedFile() { if (!temp.empty()) ::unlink(temp.c_str()); }

    void publish() {
        fs::rename(temp,destination);
        temp.clear();
    }
};

bool checkOutput(const fs::path &path) {
    const auto status = fs::symlink_status(path);
    if (fs::exists(status) && !fs::is_regular_file(status))
        throw std::runtime_error("Expected a regular output file: " + path.string());
    return fs::exists(status);
}

fs::path outputPath(const fs::path &path) {
    // Resolve only the parent. Reject dangling links as well as existing links.
    auto target = fs::canonical(fs::absolute(path).parent_path()) / path.filename();
    checkOutput(target);
    return target;
}

// Feed the exact bytes to sha256sum. Anonymous streams avoid pipe deadlocks
// and neither file names nor package metadata enter a shell command.
string sha256(const string &bytes) {
    auto close = [](FILE *stream) { std::fclose(stream); };
    using Stream = std::unique_ptr<FILE,decltype(close)>;
    Stream input(std::tmpfile(),close), output(std::tmpfile(),close);
    if (!input || !output || std::fwrite(bytes.data(),1,bytes.size(),input.get()) != bytes.size() ||
        std::fseek(input.get(),0,SEEK_SET) != 0)
        throw std::runtime_error("Cannot prepare sha256sum input");
    auto child = ::fork();
    if (child < 0) throw std::runtime_error("Cannot launch sha256sum");
    if (child == 0) {
        if (::dup2(::fileno(input.get()),STDIN_FILENO) < 0 || ::dup2(::fileno(output.get()),STDOUT_FILENO) < 0)
            ::_exit(126);
        ::execlp("sha256sum","sha256sum",static_cast<char *>(nullptr));
        ::_exit(127);
    }
    int status;
    while (::waitpid(child,&status,0) < 0)
        if (errno != EINTR) throw std::runtime_error("Cannot wait for sha256sum");
    std::array<char,69> result{};
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || std::fseek(output.get(),0,SEEK_SET) != 0 ||
        std::fread(result.data(),1,result.size(),output.get()) != 68 || std::ferror(output.get()) ||
        string(result.data()+64,4) != "  -\n" || !vulir::binding::digest(string(result.data(),64)))
        throw std::runtime_error("sha256sum failed or returned an invalid SHA-256 digest");
    return string(result.data(),64);
}

string readBytes(const fs::path &file) {
    if (!fs::is_regular_file(file)) throw std::runtime_error("Expected a regular file: " + file.string());
    std::ifstream in;
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.open(file,std::ios::binary);
    string bytes(fs::file_size(file),'\0');
    in.read(bytes.data(),bytes.size());
    return bytes;
}

void exportBinding(const Options &opts) {
    using namespace vulir;
    binding::Identity id{opts.package,*opts.role,opts.name,opts.logical,opts.implementation,opts.semanticKey};
    id.validate();
    const auto source = fs::canonical(opts.unit);
    const auto output = outputPath(opts.output);
    const auto bindingFile = outputPath(opts.binding);
    const auto draft = output.lexically_relative(bindingFile.parent_path()).generic_string();
    id.check(binding::relativePath(draft),"/draft","Write the Draft under the binding directory");
    id.check(output != bindingFile,"/draft","Draft and binding must be distinct",ErrorCode::IR_BIND);
    for (const auto &path : {output,bindingFile}) {
        id.check(!fs::exists(path) || !fs::equivalent(source,path),"/source","Output would overwrite input");
        for (auto dir = source.parent_path(); dir != dir.root_path(); dir = dir.parent_path())
            if (fs::is_regular_file(dir / "manifest.json"))
                id.check(!binding::inside(dir,path),
                         "/draft","Write the Draft and binding outside the package");
    }
    const auto bytes = readBytes(source);
    auto result = vulcpp::convertPackageUnit(source,id);
    if (!result.ok()) raiseDiagnostic(result.status);
    const auto &design = *result.value;
    auto encoded = encodeDraft(design.document);
    if (!encoded.ok()) raiseDiagnostic(encoded.status);
    nlohmann::json record = {{"version",1},{"package",id.package},{"role",binding::roleName(id.role)},
        {"name",id.name},{"source",id.source},{"draft",draft},{"sourceDigest",sha256(bytes)},
        {"draftDigest",sha256(*encoded.value)}};
    if (!id.implementation.empty()) record["implementation"] = id.implementation;
    if (!id.semanticKey.empty()) record["semanticKey"] = id.semanticKey;
    if (!design.environment.assets.empty()) record["assets"] = design.environment.assets;
    const auto &headers = design.environment.simulation_headers;
    if (!headers.empty() && !headers.begin()->second.empty()) record["simulationHeaders"] = headers.begin()->second;
    const auto json = record.dump(2) + "\n";
    StagedFile unit(output,*encoded.value), bindingOutput(bindingFile,json);
    id.check(readBytes(source) == bytes,"/sourceDigest","Source changed during conversion",ErrorCode::IR_STALE);
    // Publish the binding last. Keep an existing Draft under the temporary
    // name until the second rename succeeds so a failure can restore it.
    const bool previous = checkOutput(output);
    if (previous) {
        if (::renameat2(AT_FDCWD,unit.temp.c_str(),AT_FDCWD,output.c_str(),RENAME_EXCHANGE))
            throw fs::filesystem_error("Cannot replace Draft",output,{errno,std::generic_category()});
    } else unit.publish();
    try {
        id.check(readBytes(output) == *encoded.value && readBytes(source) == bytes,
                 "/draftDigest","Input changed before publishing binding",ErrorCode::IR_STALE);
        checkOutput(bindingFile);
        bindingOutput.publish();
    } catch (...) {
        if (previous) {
            string backup;
            backup.swap(unit.temp); // Keep the backup if restoration itself fails.
            fs::rename(backup,output);
        } else fs::remove(output);
        throw;
    }
}

int report(const vulir::Diagnostic &d) {
    std::cerr << "vulcpp2ir: " << d.name();
    if (!d.path.empty()) std::cerr << " at " << d.path;
    std::cerr << ": " << d.message << '\n';
    return 1;
}
} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && (string(argv[1]) == "--help" || string(argv[1]) == "-h")) {
        std::cout << usage;
        return 0;
    }
    try {
        const auto opts = parse(argc, argv);
        if (!opts.binding.empty()) { exportBinding(opts); return 0; }
        auto result = opts.unit.empty() ? vulcpp::convertProject(opts.project, opts.top, opts.main)
                                        : vulcpp::convertUnit(opts.unit, opts.role);
        if (!result.ok()) return report(result.status);
        const auto &doc = result.value->document;
        if (auto status = vulir::checkSyntax(doc); !status.ok()) return report(status);
        auto encoded = vulir::encodeDraft(doc);
        if (!encoded.ok()) return report(encoded.status);
        if (fs::exists(opts.output)) {
            for (const auto &[_, source] : result.value->environment.sources)
                if (fs::equivalent(opts.output, source.file))
                    throw std::runtime_error("Output would overwrite input " + source.file);
        }
        StagedFile(opts.output,*encoded.value).publish();
        return 0;
    } catch (const std::invalid_argument &e) {
        std::cerr << "vulcpp2ir: " << e.what() << '\n' << usage;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "vulcpp2ir: " << e.what() << '\n';
        return 1;
    }
}
