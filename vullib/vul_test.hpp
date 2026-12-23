#pragma once
// Host-side TestMain helpers. No design or RTL logic is generated here.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <tuple>
#include <type_traits>
#include "fixint.hpp"

namespace vul_test {
inline uint64_t setting(const char *key, uint64_t fallback) {
    auto text = std::getenv(key);
    return text ? std::strtoull(text, nullptr, 10) : fallback;
}
inline uint64_t seed() { return setting("VUL_SEED", 37); }
inline uint64_t cycles() { return setting("VUL_CYCLES", 1000); }

// Fixed-latency producers cannot wait for the consumer. All counts start
// at the same reset, count accepted transfers and must not wrap in a test.
template<uint64_t Depth>
void check_pipeline_credits(uint64_t cycle, uint64_t issued, uint64_t returned,
                            uint64_t drained, uint64_t reserved) {
    static_assert(Depth > 0);
    if (drained <= returned && returned <= issued &&
        reserved == issued - drained && reserved <= Depth) return;
    std::fprintf(stderr, "E_PIPE_CREDITS cycle=%llu depth=%llu issued=%llu returned=%llu "
                         "drained=%llu reserved=%llu (drained <= returned <= issued, "
                         "reserved = issued - drained <= depth)\n",
                 static_cast<unsigned long long>(cycle), static_cast<unsigned long long>(Depth),
                 static_cast<unsigned long long>(issued), static_cast<unsigned long long>(returned),
                 static_cast<unsigned long long>(drained), static_cast<unsigned long long>(reserved));
    std::exit(1);
}

namespace detail {
// SplitMix64 gives deterministic samples independent of the host C library.
inline uint64_t next(uint64_t &state) {
    uint64_t n = (state += 0x9e3779b97f4a7c15ULL);
    n = (n ^ (n >> 30)) * 0xbf58476d1ce4e5b9ULL;
    n = (n ^ (n >> 27)) * 0x94d049bb133111ebULL;
    return n ^ (n >> 31);
}

template<class T> void fill(T &v, uint64_t &state);
template<uint32_t N> void fill(Int<N> &v, uint64_t &state) {
    if constexpr (N <= 64) {
        v = next(state);
        return;
    }
    for (uint32_t i = 0; i < N; i += 64) {
        uint64_t word = next(state);
        if (N - i >= 64) v.template pick<64>(i) = word;
        else for (uint32_t bit = 0; bit < N - i; ++bit) v.pick(i + bit) = bool((word >> bit) & 1);
    }
}
template<class T> void fill(T &v, uint64_t &state) {
    if constexpr (requires { vul_test_fields(v); }) {
        std::apply([&](auto &...items){ (fill(items,state), ...); }, vul_test_fields(v));
    } else if constexpr (requires { vul_test_values(v); }) {
        auto choices = vul_test_values(v);
        v = choices[next(state) % choices.size()];
    } else if constexpr (requires { v.begin(); v.end(); }) {
        for (auto &item : v) fill(item,state);
    } else if constexpr (sizeof(T) > 8) {
        auto high = next(state);
        v = T((__uint128_t(high) << 64) | next(state));
    } else if constexpr (std::is_same_v<T,bool>) v = (next(state) & 1) != 0;
    else v = static_cast<T>(next(state));
}

inline std::string number(__uint128_t bits) {
    char buf[40];
    auto p = std::end(buf);
    do { *--p = char('0' + bits % 10); bits /= 10; } while (bits);
    return std::string(p,std::end(buf));
}
} // namespace detail

template<class T> T sample(uint64_t initial, uint64_t index) {
    T result{};
    uint64_t state = initial ^ (index * 0xd1342543de82ef95ULL);
    detail::fill(result,state);
    return result;
}

// Walk declared fields, never host bytes (padding and endianness vary).
template<class T> std::string encode(const T &value) {
    if constexpr (requires { vul_test_fields(value); }) {
        std::string result = "{";
        std::apply([&](const auto &...fields){
            ((result += (result.size() == 1 ? "" : ",") + encode(fields)), ...);
        }, vul_test_fields(value));
        return result + "}";
    } else if constexpr (requires { value.get_data(); }) {
        auto words = value.get_data();
        if (words.size() == 1) return detail::number(words[0]);
        return encode(words);
    } else if constexpr (requires { value.begin(); value.end(); }) {
        std::string result = "[";
        for (const auto &item : value) {
            if (result.size() > 1) result += ',';
            result += encode(item);
        }
        return result + "]";
    } else if constexpr (std::is_enum_v<T>) {
        return encode(static_cast<std::underlying_type_t<T>>(value));
    } else {
        if constexpr (std::is_signed_v<T> || std::is_same_v<T,__int128_t>)
            if (value < 0) return "-" + detail::number(0 - __uint128_t(value));
        return detail::number(__uint128_t(value));
    }
}

template<class... T>
void event(const char *path, uint64_t cycle, const T &...data) {
    std::string record = "EVENT root " + std::to_string(cycle) + " " + path;
    ((record += " " + encode(data)), ...);
    std::puts(record.c_str());
}
template<class... T>
void transfer(const char *path, uint64_t cycle, bool valid, bool ready, const T &...data) {
    if (valid && ready) event(path,cycle,valid,ready,data...);
    else event(path,cycle,valid,ready);
}
template<class A, class B>
void expect(const A &actual, const B &expected, const char *file, int line, const char *expression) {
    if constexpr ((requires { actual.get_data(); } || requires { expected.get_data(); })
                  && requires { bool(actual == expected); }) {
        if (actual == expected) return;
    }
    auto a = encode(actual), b = encode(expected);
    if (a == b) return;
    std::fprintf(stderr, "%s:%d: E_EXPECT: %s got %s expected %s\n",file,line,
                 expression,a.c_str(),b.c_str());
    std::exit(EXIT_FAILURE);
}
} // namespace vul_test

#define VUL_EVENT(...) ::vul_test::event(__VA_ARGS__)
#define VUL_TRANSFER(...) ::vul_test::transfer(__VA_ARGS__)
#define VUL_EXPECT_EQ(actual,expected) ::vul_test::expect((actual),(expected),__FILE__,__LINE__,#actual)
#define VUL_EXPECT_LATENCY(start,end,delay) VUL_EXPECT_EQ((end)-(start),(delay))
