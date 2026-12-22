#include "generator_detail.hpp"
#include "apiinline/utils.hpp"
#include "errormsg.hpp"

#include <algorithm>
#include <array>
#include <fstream>

namespace vulcomponent::detail {
namespace {
using std::string;
using std::string_view;

// Keep includes at file scope. Each generated helper file is scoped separately
// so a standard header never declares e.g. a nested std. Use Clang tokens to
// distinguish directives from comments, string literals and macro bodies.
size_t lineEnd(string_view source, size_t start) {
    while (true) {
        const auto lf = source.find('\n',start);
        if (lf == string_view::npos) return source.size();
        const auto end = lf && source[lf-1] == '\r' ? lf-1 : lf;
        if (!end || source[end-1] != '\\') return lf+1;
        start = lf+1;
    }
}

string scopedCode(const Path &file, const string &scope, std::set<string> &macros) {
    std::ifstream in(file,std::ios::binary);
    if (!in) throw VulException("Cannot read generated model " + file.string());
    string code(std::istreambuf_iterator<char>(in),{});
    if (code.starts_with("\xef\xbb\xbf")) code.erase(0,3);
    if (!code.ends_with('\n')) code += '\n';
    const string open = "namespace " + scope + " {\n";
    string result = open + "#line 1\n";
    if (code.find('#') == string::npos) return result + code + "}\n";

    // Only the raw lexer is needed. Hide the program from semantic analysis
    // and avoid opening its includes before it reaches the simulation compiler.
    constexpr string_view prefix = "#if 0\n";
    auto tokens = apiinline::tokenizeWithLibclang(string(prefix) + code + "#endif\n");
    if (tokens.empty()) throw VulException("E_INTERFACE: cannot tokenize " + file.string());
    size_t index = 0, line = 1, copied = 0;
    while (index < tokens.size() && tokens[index].start < prefix.size()) ++index;
    for (size_t start = 0, end; start < code.size(); start = end) {
        end = lineEnd(code,start);
        std::array<string_view,3> words{};
        size_t count = 0;
        while (index < tokens.size() && tokens[index].start < prefix.size() + end) {
            const auto &token = tokens[index++];
            if (token.end > prefix.size() + end)
                end = lineEnd(code,token.end - prefix.size());
            if (token.kind != CXToken_Comment && count < words.size())
                words[count++] = token.spelling;
        }
        line += std::count(code.begin()+start,code.begin()+end,'\n');
        if (words[0] != "#") continue;
        if (words[1] == "define" || words[1] == "undef") {
            if (!words[2].empty()) macros.emplace(words[2]);
        } else if (words[1] == "include" || words[1] == "include_next" || words[1] == "import") {
            result.append(code,copied,start-copied);
            result += "}\n";
            result.append(code,start,end-start);
            result += open + "#line " + std::to_string(line) + "\n";
            copied = end;
        }
    }
    result.append(code,copied);
    return result + "}\n";
}

void writeFile(const Path &file, const string &code) {
    std::filesystem::create_directories(file.parent_path());
    if (std::filesystem::exists(file)) throw VulException("E_SYMBOL: duplicate model file " + file.string());
    std::ofstream out(file);
    if (!(out << code << std::flush)) throw VulException("Cannot write generated model " + file.string());
}
} // namespace

string modelScope(const Package &package) {
    return "vulcomp_model_" + package.artifact_key;
}

// Both the standalone check and the simulator consume these copies. The
// protocol files, generator cache and 'vulcomp generate' exports stay verbatim.
void copyGeneratedModel(const Package &package, const Files &files, const Path &output) {
    const auto &entry = package.simulation.front().source;
    const auto scope = modelScope(package);
    std::set<string> macros;
    for (const auto &file : files.sources) {
        writeFile(output / file,scopedCode(package.root / file,scope,macros));
    }
    macros.clear();
    for (const auto &file : files.support) {
        if (file == entry) continue;
        if (file.extension() == ".h" || file.extension() == ".hpp")
            writeFile(output / file,scopedCode(package.root / file,scope,macros));
        else {
            std::filesystem::create_directories((output / file).parent_path());
            std::filesystem::copy_file(package.root / file,output / file);
        }
    }
    const auto model = scopedCode(package.root / entry,scope,macros);
    // The simulator includes every adapter in one translation unit. Share
    // the entry within one specialization, but do not let its include guards
    // or helper macros suppress another specialization with the same names.
    string header = "#pragma once\n";
    for (const auto &name : macros) header += "#pragma push_macro(\"" + name + "\")\n";
    header += model;
    for (const auto &name : macros) header += "#pragma pop_macro(\"" + name + "\")\n";
    writeFile(output / entry,header);
}
} // namespace vulcomponent::detail
