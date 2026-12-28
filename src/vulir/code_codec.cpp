#include "code_codec.hpp"
#include "diagnostic.hpp"
#include <array>

namespace vulir {
namespace {
constexpr std::string_view alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr auto digits = [] {
    std::array<int, 256> table;
    table.fill(-1);
    for (int i = 0; i < 64; ++i) table[alphabet[i]] = i;
    return table;
}();

[[noreturn]] void reject(const string &path, const char *reason) {
    raiseDiagnostic(failure(ErrorCode::IR_JSON, reason, path));
}

string encode(std::string_view plain) {
    string out;
    out.reserve((plain.size() + 2) / 3 * 4);
    unsigned bits = 0, count = 0;
    for (unsigned char byte : plain) {
        bits = (bits << 8) | byte;
        count += 8;
        while (count >= 6) {
            count -= 6;
            out += alphabet[(bits >> count) & 63];
        }
    }
    if (count) out += alphabet[(bits << (6 - count)) & 63];
    while (out.size() % 4) out += '=';
    return out;
}

string decode(std::string_view text, const string &path) {
    if (text.size() % 4) reject(path, "Expected padded Base64");
    // Consume at most two trailing '='. Any other '=' is an invalid digit.
    if (text.ends_with('=')) text.remove_suffix(1);
    if (text.ends_with('=')) text.remove_suffix(1);
    string out;
    out.reserve(text.size() / 4 * 3 + 2);
    unsigned bits = 0, count = 0;
    for (unsigned char byte : text) {
        int digit = digits[byte];
        if (digit < 0) reject(path, "Invalid Base64 character or padding");
        bits = (bits << 6) | unsigned(digit);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out += static_cast<char>((bits >> count) & 255);
        }
    }
    if (bits & ((1u << count) - 1)) reject(path, "Nonzero Base64 padding bits");
    return out;
}
} // namespace

bool validCodeText(std::string_view text) {
    // Constrain the second byte to exclude overlong encodings, surrogate
    // code points and values beyond U+10FFFF. Reject embedded NUL as well.
    unsigned remaining = 0, low = 0x80, high = 0xbf;
    for (unsigned char byte : text) {
        if (remaining) {
            if (byte < low || byte > high) return false;
            low = 0x80;
            high = 0xbf;
            --remaining;
        } else if (!byte) return false;
        else if (byte < 0x80) continue;
        else if (byte < 0xc2 || byte > 0xf4) return false;
        else {
            remaining = byte < 0xe0 ? 1 : byte < 0xf0 ? 2 : 3;
            if (byte == 0xe0) low = 0xa0;
            if (byte == 0xed) high = 0x9f;
            if (byte == 0xf0) low = 0x90;
            if (byte == 0xf4) high = 0x8f;
        }
    }
    return remaining == 0;
}

Code parseCode(std::string_view lang, std::string_view text, const string &path) {
    Code code;
    if (lang == code.lang) code.text = text;
    else if (lang == "vulcppb64") code.text = decode(text, path + "/text");
    else reject(path + "/lang", "Unsupported code language");
    if (!validCodeText(code.text)) reject(path + "/text", "Expected UTF-8 code without NUL");
    return code;
}

Code formatCode(std::string_view plain, CodePolicy policy, const string &path) {
    if (!validCodeText(plain)) reject(path + "/text", "Expected UTF-8 code without NUL");
    if (policy == CodePolicy::Base64 ||
        (policy == CodePolicy::Auto && plain.find_first_of("\r\n") != std::string_view::npos))
        return Code{encode(plain), "vulcppb64"};
    return Code{string(plain)};
}
} // namespace vulir
