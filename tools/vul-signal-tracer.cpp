// SPDX-License-Identifier: Apache-2.0

#include <utility>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using std::string;

constexpr auto usage =
    "Usage: vul-signal-tracer -r RTL_DIR -s SRC_DIR -m MODULE -n SIGNAL\n"
    "       vul-signal-tracer RTL_DIR SRC_DIR MODULE.SIGNAL\n"
    "  -r, --rtl-dir  vulrtlgen output directory (without --release)\n"
    "  -s, --src-dir  VUL source directory\n"
    "  -m, --module   emitted SystemVerilog module name\n"
    "  -n, --signal   signal name, optionally qualified by a pipeline scope\n";

struct Query {
    fs::path rtl, source;
    string module, signal;
};

Query parse(int argc, char **argv) {
    Query q;
    if ((argc == 4 || argc == 5) && argv[1][0] != '-') {
        q = {argv[1], argv[2], argv[3], argc == 5 ? argv[4] : ""};
    } else {
        for (int i = 1; i < argc; ++i) {
            string flag = argv[i];
            if (++i == argc) throw std::invalid_argument("Missing value for " + flag);
            if (flag == "-r" || flag == "--rtl-dir" || flag == "-o") q.rtl = argv[i];
            else if (flag == "-s" || flag == "--src-dir") q.source = argv[i];
            else if (flag == "-m" || flag == "--module") q.module = argv[i];
            else if (flag == "-n" || flag == "--signal") q.signal = argv[i];
            else throw std::invalid_argument("Unknown option " + flag);
        }
    }
    if (q.signal.empty()) {
        auto dot = q.module.find('.');
        if (dot != string::npos) {
            q.signal = q.module.substr(dot + 1);
            q.module.resize(dot);
        }
    }
    if (q.rtl.empty() || q.source.empty() || q.module.empty() || q.signal.empty())
        throw std::invalid_argument("Expected both directories, a module and a signal");
    for (auto dir : {q.rtl, q.source})
        if (!fs::is_directory(dir)) throw std::runtime_error("Not a directory: " + dir.string());
    return q;
}

struct Location {
    string file;
    unsigned line, column;
};

struct Match {
    fs::path rtl;
    string name;
    string relation;
    unsigned line;
    std::vector<Location> locations;
};

Match findSignal(const Query &q) {
    bool has_index = false, has_module = false;
    std::vector<Match> matches;
    for (const auto &entry : fs::recursive_directory_iterator(q.rtl)) {
        if (!entry.path().string().ends_with(".sv.signals") || !entry.is_regular_file()) continue;
        std::ifstream index(entry.path());
        string line;
        if (!std::getline(index, line) || !line.starts_with("VUL-SIGNALS 1 "))
            throw std::runtime_error("Invalid signal index " + entry.path().string());
        has_index = true;
        if (line != "VUL-SIGNALS 1 " + q.module) continue;
        has_module = true;
        auto rtl = entry.path();
        rtl.replace_extension();
        if (!fs::is_regular_file(rtl)) throw std::runtime_error("Missing RTL file " + rtl.string());
        while (std::getline(index, line)) {
            auto end = line.find(' ');
            if (end == string::npos) throw std::runtime_error("Invalid entry in " + entry.path().string());
            auto name = line.substr(0, end);
            if (name != q.signal && !name.ends_with("." + q.signal)) continue;
            Match match{rtl, name, {}, 0, {}};
            std::istringstream fields(line.substr(end + 1));
            if (!(fields >> match.line >> match.relation) || !match.line)
                throw std::runtime_error("Invalid signal record for " + name);
            while (fields >> std::ws && !fields.eof()) {
                Location loc;
                if (!(fields >> std::quoted(loc.file) >> loc.line >> loc.column) || !loc.line)
                    throw std::runtime_error("Invalid source location for " + name);
                match.locations.push_back(std::move(loc));
            }
            matches.push_back(std::move(match));
        }
    }
    if (!has_index) throw std::runtime_error("No signal index. Regenerate with vulrtlgen without --release.");
    if (!has_module) throw std::runtime_error("Module not found: " + q.module);
    if (matches.empty()) throw std::runtime_error("Signal not found: " + q.module + "." + q.signal);
    // An exact module-level name wins over shorthand for a nested scope.
    bool exact = false;
    for (const auto &m : matches) exact |= m.name == q.signal;
    if (exact) std::erase_if(matches, [&](const Match &m) { return m.name != q.signal; });
    if (matches.size() != 1) {
        string error = "Ambiguous signal. Specify a unique module directory and qualified name";
        for (const auto &m : matches) error += "\n  " + m.rtl.string() + " " + m.name;
        throw std::runtime_error(error);
    }
    return std::move(matches.front());
}

// Match complete trailing path components so moving the source tree does not
// invalidate a trace. Never silently select among equally good candidates.
fs::path resolve(const fs::path &root, const fs::path &original) {
    fs::path best;
    size_t score = 0;
    bool ambiguous = false;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        if (entry.path().filename() != original.filename() || !entry.is_regular_file()) continue;
        auto a = original.lexically_normal(), b = fs::absolute(entry.path()).lexically_normal();
        size_t common = 0;
        while (a.has_filename() && b.has_filename() && a.filename() == b.filename()) {
            ++common;
            a = a.parent_path();
            b = b.parent_path();
        }
        if (common > score) {
            best = entry.path();
            score = common;
            ambiguous = false;
        } else if (common == score) ambiguous = true;
    }
    if (ambiguous) throw std::runtime_error("Ambiguous source file under " + root.string() + ": " + original.string());
    if (!score) throw std::runtime_error("Source file not found under " + root.string() + ": " + original.string());
    return best;
}

int trace(const Query &q) {
    const auto match = findSignal(q);
    std::cout << q.module << "." << match.name << "  " << match.rtl.string() << ":" << match.line << '\n';
    if (match.locations.empty()) throw std::runtime_error("No VUL source location recorded for this signal");
    if (match.relation == "use") std::cout << "Inferred from direct RTL consumers\n";
    if (match.relation == "pipeline") std::cout << "Enclosing pipeline declaration only\n";
    struct Source {
        fs::path path;
        std::vector<string> lines;
    };
    std::map<string, Source> files;
    bool complete = true;
    for (const auto &loc : match.locations) {
        auto [it, inserted] = files.try_emplace(loc.file);
        auto &source = it->second;
        if (inserted) {
            try {
                source.path = resolve(q.source, loc.file);
                std::ifstream input(source.path);
                if (!input) throw std::runtime_error("Cannot read " + source.path.string());
                for (string line; std::getline(input, line);) source.lines.push_back(std::move(line));
            } catch (const std::exception &error) {
                std::cerr << error.what() << '\n';
                complete = false;
            }
        }
        auto path = source.path.empty() ? loc.file : source.path.string();
        std::cout << path << ":" << loc.line << ":" << loc.column;
        if (loc.line <= source.lines.size()) std::cout << "  " << source.lines[loc.line - 1];
        else {
            std::cout << "  <source unavailable>";
            complete = false;
        }
        std::cout << '\n';
    }
    return complete ? 0 : 1;
}
} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && (string(argv[1]) == "-h" || string(argv[1]) == "--help")) {
        std::cout << usage;
        return 0;
    }
    try {
        return trace(parse(argc, argv));
    } catch (const std::invalid_argument &e) {
        std::cerr << e.what() << '\n' << usage;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "vul-signal-tracer: " << e.what() << '\n';
        return 1;
    }
}
