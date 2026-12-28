// This process has no converter, editor, or Core. Its stdout is the re-encoded document.
#include "vulir/draft.hpp"
#include "vulir/code_codec.hpp"
#include <fstream>
#include <iostream>

namespace {
using namespace vulir;

int codecTest() {
    const vector<string> samples{"", "f", "fo", "abc", "YWJj", "计🙂\r\n\t\"\\  \n\n",
                                 "\r", "\n", "foo\rbar", "\\n", "auto x = 1;\nreturn x;\n"};
    for (const auto &plain : samples) {
        for (auto policy : {CodePolicy::Auto, CodePolicy::Plain, CodePolicy::Base64}) {
            const bool base64 = policy == CodePolicy::Base64 ||
                (policy == CodePolicy::Auto && plain.find_first_of("\r\n") != string::npos);
            const auto code = formatCode(plain, policy);
            if (code.lang != (base64 ? "vulcppb64" : "vulcpp") ||
                parseCode(code.lang, code.text, "/sample") != Code{plain}) return 1;
        }
    }
    if (formatCode(samples.back()) != Code{"YXV0byB4ID0gMTsKcmV0dXJuIHg7Cg==", "vulcppb64"} ||
        parseCode("vulcpp", "YWJj", "") != Code{"YWJj"} ||
        parseCode("vulcppb64", "YWJj", "") != Code{"abc"} ||
        parseCode("vulcppb64", "WVdKag==", "") != Code{"YWJj"}) return 1;
    for (const auto &invalid : vector<string>{string("a\0b", 3), "\xc0\x80", "\xe0\x80\x80", "\xed\xa0\x80",
                                             "\xf4\x90\x80\x80", "\xf0\x80\x80\x80", "\xf0\x90", "\xff"}) {
        for (const string path : {"", "/bases/sim~1x~0y.cpp"}) {
            try {
                if (path.empty()) formatCode(invalid, CodePolicy::Base64);
                else formatCode(invalid, CodePolicy::Auto, path);
                return 1;
            } catch (const std::exception &error) {
                auto status = diagnose({}, error);
                if (status.code != ErrorCode::IR_JSON || status.path != path + "/text") return 1;
            }
        }
    }
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    using namespace vulir;
    if (argc == 2 && string(argv[1]) == "--codec") return codecTest();
    if (argc != 2 && !(argc == 3 && string(argv[2]) == "--draft")) return 2;
    auto report = [&](const Diagnostic &error) {
        std::cerr << argv[1] << " " << error.name() << " " << error.path << " " << error.message << '\n';
        return 1;
    };
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) return 2;
    string bytes(std::istreambuf_iterator<char>{input}, {});
    auto loaded = decodeDraft(bytes);
    if (!loaded.ok()) return report(loaded.status);
    if (argc == 2) {
        auto status = checkSyntax(*loaded.value);
        if (!status.ok()) return report(status);
    }
    auto encoded = encodeDraft(*loaded.value);
    if (!encoded.ok()) return report(encoded.status);
    std::cout << *encoded.value;
    return 0;
}
