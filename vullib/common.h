// MIT License

// Copyright (c) 2025 Meng Chengzhen, in Shandong University

// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:

// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.

// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <memory>

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define FORCE_INLINE inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define FORCE_INLINE __forceinline
#else
#define FORCE_INLINE inline
#endif

static_assert(sizeof(bool) == 1, "sizeof(bool) == 1");
static_assert(sizeof(__uint128_t) == 16, "sizeof(__uint128_t) == 16");
static_assert(sizeof(__int128_t) == 16, "sizeof(__int128_t) == 16");
static_assert(sizeof(uint64_t) == 8, "sizeof(uint64) == 8");
static_assert(sizeof(int64_t) == 8, "sizeof(int64) == 8");
static_assert(sizeof(uint32_t) == 4, "sizeof(uint32) == 4");
static_assert(sizeof(int32_t) == 4, "sizeof(int32) == 4");
static_assert(sizeof(uint16_t) == 2, "sizeof(uint16) == 2");
static_assert(sizeof(int16_t) == 2, "sizeof(int16) == 2");
static_assert(sizeof(uint8_t) == 1, "sizeof(uint8) == 1");
static_assert(sizeof(int8_t) == 1, "sizeof(int8) == 1");

using int128_t = __int128_t;
using uint128_t = __uint128_t;

using int8 = int8_t;
using uint8 = uint8_t;
using int16 = int16_t;
using uint16 = uint16_t;
using int32 = int32_t;
using uint32 = uint32_t;
using int64 = int64_t;
using uint64 = uint64_t;
using int128 = __int128_t;
using uint128 = __uint128_t;

constexpr uint32_t log2ceil(uint32_t n) {
    return (n <= 1) ? 0 : 1 + log2ceil((n + 1) >> 1);
}
constexpr uint64_t log2ceil(uint64_t n) {
    return (n <= 1) ? 0 : 1 + log2ceil((n + 1) >> 1);
}

// VUL constant-expression intrinsic, also available inside generated C++.
inline constexpr int64_t clog2(int64_t value) {
    int64_t result = 0;
    for (int64_t remaining = value > 1 ? value - 1 : 0; remaining > 0; remaining >>= 1) {
        ++result;
    }
    return result;
}
