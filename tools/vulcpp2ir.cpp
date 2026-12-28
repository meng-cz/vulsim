#include "vulcpp/convert.hpp"
#include "vulir/draft.hpp"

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
    "       vulcpp2ir [-m MAIN.utb] [-t TOP.vul] [-p PROJECT] -o FILE\n"
    "Project mode requires --main or --top. --project overrides the search directory.\n"
    "Unit mode infers the role by extension and treats interface.vul as an interface.\n"
    "Use -o/--out for the destination VULIR-Draft v2 JSON file.\n"
    "Code uses vulcpp (plain) or vulcppb64 (Base64 for text containing CR or LF).\n";

struct Options {
    string unit, main, top, project, output;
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
        else if (arg == "--role") {
            if (opts.role) throw std::invalid_argument("Duplicate option --role");
            const auto role = value();
            if (role == "interface") opts.role = FileRole::Interface;
            else if (role == "module") opts.role = FileRole::Module;
            else if (role == "header") opts.role = FileRole::Header;
            else if (role == "harness") opts.role = FileRole::Harness;
            else throw std::invalid_argument("Unknown --role " + role);
        } else throw std::invalid_argument("Unknown option " + arg);
    }
    if (opts.output.empty()) throw std::invalid_argument("Missing -o/--out");
    if (opts.unit.empty()) {
        if (opts.role) throw std::invalid_argument("--role requires --unit");
        if (opts.main.empty() && opts.top.empty())
            throw std::invalid_argument("Specify --unit, -m or -t");
    } else if (!opts.main.empty() || !opts.top.empty() || !opts.project.empty()) {
        throw std::invalid_argument("--unit cannot be combined with -m, -t or -p");
    }
    return opts;
}

// Publish only after the entire encoded document has been written and closed.
void writeAtomic(const fs::path &path, const string &bytes) {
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
        fs::rename(temp, path);
    } catch (...) {
        if (fd >= 0) ::close(fd);
        ::unlink(temp.c_str());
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
        writeAtomic(opts.output, *encoded.value);
        return 0;
    } catch (const std::invalid_argument &e) {
        std::cerr << "vulcpp2ir: " << e.what() << '\n' << usage;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "vulcpp2ir: " << e.what() << '\n';
        return 1;
    }
}
