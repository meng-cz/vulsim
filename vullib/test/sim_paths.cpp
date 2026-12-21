// Independent bit and allocation models. Keep checks live in NDEBUG builds.
#include "vullib.h"
#include <bit>
#include <cstdlib>
#include <cstdio>
#include <random>

static void check(bool ok) {
    if (!ok) std::abort();
}

static std::mt19937_64 rng(1701);

template<unsigned W>
Int<W> random_word() {
    std::array<uint64_t, Int<W>::NUM_WORDS> words{};
    for (auto &x : words) x = rng();
    if constexpr (W % 64) words.back() &= (uint64_t(1) << (W % 64)) - 1;
    return std::bit_cast<Int<W>>(words);
}

template<unsigned W>
bool bit(const Int<W> &x, unsigned i) {
    return i < W && ((x.get_data()[i / 64] >> (i % 64)) & 1);
}

template<unsigned L, unsigned R>
void arithmetic() {
    constexpr unsigned width = L > R ? L : R;
    for (unsigned trial = 0; trial < 128; ++trial) {
        auto x = random_word<L>();
        auto y = random_word<R>();
        if (trial == 0) { x = ~Int<L>(0); y = ~Int<R>(0); }
        if (trial == 1) { x = 0; y = 1; }
        const auto sum = x + y;
        const auto diff = x - y;
        const auto prod = x * y;
        unsigned carry = 0, borrow = 0, column = 0;
        for (unsigned k = 0; k < L + R; ++k) {
            if (k < width) {
                carry += bit(x, k) + bit(y, k);
                int d = int(bit(x, k)) - int(bit(y, k)) - int(borrow);
                check(bit(sum, k) == (carry & 1) && bit(diff, k) == (d & 1));
                carry >>= 1;
                borrow = d < 0;
            }
            for (unsigned i = 0; i <= k && i < L; ++i)
                column += bit(x, i) && bit(y, k-i);
            check(bit(prod, k) == (column & 1));
            column >>= 1;
        }
    }
}

template<unsigned W>
void shifts() {
    for (unsigned shift = 0; shift <= W + 1; ++shift) {
        auto x = random_word<W>();
        for (unsigned sign = 0; sign <= 1; ++sign) {
            x.template at<W-1>() = bool(sign);
            const auto left = x << shift;
            const auto right = x >> shift;
            const auto arith = x.sint() >> shift;
            for (unsigned k = 0; k < W; ++k) {
                check(bit(left, k) == (k >= shift && bit(x, k-shift)));
                check(bit(right, k) == bit(x, k+shift));
                check(bit(arith, k) == (shift < W && (k+shift < W ? bit(x, k+shift) : bool(sign))));
            }
        }
    }
}

template<unsigned W>
void slices() {
    for (unsigned lo = 0; lo + W <= 193; ++lo) {
        auto x = random_word<193>();
        auto original = x;
        unsigned from = 193-W-lo;
        x.pick<W>(lo) = x.pick<W>(from);
        for (unsigned k = 0; k < 193; ++k)
            check(bit(x, k) == bit(original, k >= lo && k < lo+W ? from+k-lo : k));
    }
}

template<unsigned N, bool Rotate, bool FreeFirst>
void pool() {
    VulIDPool<N, 2, 2, Rotate, FreeFirst> dut;
    std::array<bool, N> used{};
    unsigned cursor = 0;
    for (unsigned i = 0; i < 10000; ++i) {
        if (i % 997 == 0) {
            dut.clrnext();
            dut.apply_next_tick();
            used = {};
            cursor = 0;
        }
        const unsigned a = rng() % (N+2), b = (i%4 ? rng() % (N+2) : a);
        const bool fa = a < N && used[a], fb = b < N && used[b] && b != a;
        auto release = [&] { if (fa) used[a] = false; if (fb) used[b] = false; };
        auto take = [&] {
            for (unsigned j = 0; j < N; ++j) {
                unsigned pos = (cursor + j) % N;
                if (used[pos]) continue;
                used[pos] = true;
                if (Rotate) cursor = (pos + 1) % N;
                return pos;
            }
            return N;
        };
        if (FreeFirst) release();
        const unsigned x = take(), y = take();
        if (!FreeFirst) release();
        dut.template freenext<0>(a);
        dut.template freenext<1>(b);
        dut.template allocnext<0>();
        dut.template allocnext<1>();
        dut.apply_next_tick();
        check(dut.template freed<0>() == fa && dut.template freed<1>() == fb);
        check(dut.template allocated<0>() == (x < N) && dut.template allocated<1>() == (y < N));
        check(dut.template id<0>() == (x < N ? x : 0) && dut.template id<1>() == (y < N ? y : 0));
    }
}

struct Hash {
    static constexpr unsigned width = 130;
    static auto hash(const Int<130> &x) { return x; }
    static bool equal(const Int<130> &x, const Int<130> &y) { return x == y; }
};

template<unsigned Sets>
void map_rows() {
    VulMap<Int<130>, unsigned, Hash, Sets, 1, 0, true, true, true> map;
    for (unsigned i = 1; i <= 1024; ++i) {
        auto key = random_word<130>();
        unsigned rem = 0;
        for (unsigned j = 130; j > 0; --j) rem = (2 * rem + bit(key, j-1)) % Sets;
        map.readnext(key);
        map.writenext(key, i);
        map.apply_next_tick();
        check(map.hit() && map.value() == i);
        map.writenext(Int<130>(rem), i+1);
        map.readnext(key);
        map.apply_next_tick();
        check(!map.hit() && map.value() == 0);
        map.apply_next_tick();
        check(!map.hit() && map.value() == 0);
    }
}

int main() {
    arithmetic<1, 64>(); arithmetic<65, 37>(); arithmetic<127, 129>();
    arithmetic<256, 192>(); arithmetic<201, 320>();
    shifts<65>(); shifts<93>(); shifts<127>(); shifts<128>();
    slices<1>(); slices<21>(); slices<63>(); slices<64>();
    pool<1, true, false>(); pool<64, false, true>();
    pool<65, true, true>(); pool<130, true, false>();
    map_rows<32>(); map_rows<61>();
    std::puts("PASS arithmetic, shifts, overlapping slices, ID pools and wide MAP keys");
}
