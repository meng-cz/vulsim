// Compare the raw lexer used by RTL passes with the AST-backed libclang path.
#include "apiinline/utils.hpp"
#include <iostream>
#include <stdexcept>

using namespace apiinline;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

CXChildVisitResult countFunctions(CXCursor cursor, CXCursor, CXClientData data) {
    if (clang_getCursorKind(cursor) == CXCursor_FunctionDecl) ++*static_cast<int *>(data);
    return CXChildVisit_Recurse;
}

void checkTokens(const string &code, int functions) {
    const auto raw = tokenizeWithLibclang(code);
    int visits = 0;
    const auto parsed = tokenizeWithLibclang(code, countFunctions, &visits);
    check(visits == functions, "AST visitor skipped");
    check(raw.size() == parsed.size(), "wrong number of tokens");
    for (size_t i = 0; i < raw.size(); ++i) {
        const auto &a = raw[i], &b = parsed[i];
        check(a.kind == b.kind && a.spelling == b.spelling, "token kind or spelling mismatch");
        check(a.start == b.start && a.end == b.end, "token byte offset mismatch");
    }
}
} // namespace

int main() try {
    checkTokens("", 0);
    checkTokens("// only a comment\r\n", 0);
    checkTokens(R"src(
#define LIMIT 0x1'23u
void update() {
    // do not expand names in literals or comments
    const auto text = R"(buf.setnext("x"))";
    /* write */ if constexpr (true and !false) { int value = LIMIT; }
}
)src", 1);
    checkTokens("void write() { char8_t \\u00E9 = u8'a'; i\\\nf (true) return; }\r\n", 1);
    checkTokens("auto f = []<class T>(T x) { return x; }; // no final newline", 0);

    InlineTokenCache cache;
    vector<string> lines{"a(b);"};
    const auto *before = cache.get(lines).tokens.data();
    check(cache.get({"a(", "b);"}).tokens.data() == before, "unchanged source was lexed again");
    lines[0][2] = 'c';
    check(cache.get(lines).tokens.at(2).spelling == "c", "same-length edit left stale tokens");
    check(cache.get({}).tokens.empty(), "empty source left stale tokens");

    const auto &source = cache.get({"out.setnext(ix[a.get()], expr<0,1>(value, 0));"});
    const auto &tokens = source.tokens;
    const int end = findMatching(tokens, 3, "(", ")");
    check(end > 3, "missing arguments");
    const auto args = splitTopLevelArgRanges(tokens, 4, end - 1);
    check(args.size() == 2 && args[0].data() == tokens.data() + 4, "argument token range mismatch");
    check(sourceBetween(source.code, args[1].front(), args[1].back()) == "expr<0,1>(value, 0)",
          "nested call extent mismatch");
    std::cout << "API token checks passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
