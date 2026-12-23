// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <type_traits>

namespace vuljournal {

// One session per TestMain. Never serialize object representations (padding,
// host byte order and the backing words of Int<N> are not part of the port).
class Journal {
    std::ofstream output;
    std::ifstream input;
    std::uint64_t cycle = 0, line = 0;
    bool replay = false;

    [[noreturn]] void fail(const std::string &why) const {
        std::cerr << "E_JOURNAL cycle=" << cycle << " line=" << line << " " << why << std::endl;
        std::exit(1);
    }

    std::string exchange(const std::string &key, const std::string &data, bool drive) {
        ++line;
        const auto prefix = std::to_string(cycle) + "\t" + key + "\t";
        if (output.is_open()) {
            output << prefix << data << '\n';
            if (!output) fail("cannot write " + key);
            return data;
        }
        std::string row;
        if (!std::getline(input, row)) fail("missing event " + key);
        if (row.compare(0, prefix.size(), prefix) != 0)
            fail("expected [" + row + "] got [" + prefix + data + "]");
        const auto saved = row.substr(prefix.size());
        if (saved.size() != data.size() || saved.find_first_not_of("01") != std::string::npos)
            fail("invalid width or data for " + key);
        if ((!replay || !drive) && saved != data)
            fail(key + " expected=" + saved + " got=" + data);
        return saved;
    }

    // Pure queries within one interval commute. C++ leaves the evaluation
    // order of arguments unspecified. Preserve repeated reads of each field.
    std::vector<std::pair<std::string, std::string>> queries;
    void flushQueries() {
        if (queries.empty()) return;
        std::stable_sort(queries.begin(), queries.end(),
                         [](const auto &a, const auto &b) { return a.first < b.first; });
        for (const auto &[key, value] : queries) exchange(key, value, false);
        queries.clear();
    }

public:
    Journal() {
        const char *record = std::getenv("VUL_RECORD");
        const char *check = std::getenv("VUL_CHECK");
        const char *play = std::getenv("VUL_REPLAY");
        if (int(record != nullptr) + int(check != nullptr) + int(play != nullptr) > 1)
            fail("choose one of VUL_RECORD, VUL_CHECK and VUL_REPLAY");
        if (record) {
            output.open(record);
            if (!output) fail(std::string("cannot record to ") + record);
        } else if (check || play) {
            replay = play != nullptr;
            input.open(play ? play : check);
            if (!input) fail(std::string("cannot read ") + (play ? play : check));
        }
    }

    bool active() const { return output.is_open() || input.is_open(); }
    void event(const std::string &key, bool bit = true) {
        if (!active()) return;
        flushQueries();
        exchange(key, bit ? "1" : "0", false);
    }
    void commit() { event("commit"); ++cycle; }
    void finish() {
        if (!active()) return;
        event("end");
        if (output.is_open()) {
            output.close();
            if (!output) fail("cannot finish record");
        } else if (input.peek() != std::char_traits<char>::eof() || input.bad()) {
            fail("unexpected records after end");
        }
    }

    template<unsigned Width, class T>
    void field(const std::string &key, T &value, bool drive) {
        if (!active()) return;
        using Scalar = std::remove_cv_t<T>;
        constexpr bool native = std::is_integral_v<Scalar> || std::is_enum_v<Scalar> ||
                                std::is_same_v<Scalar, __int128_t> || std::is_same_v<Scalar, __uint128_t>;
        using Raw = std::conditional_t<(Width > 64), __uint128_t, std::uint64_t>;
        static_assert(!native || Width <= sizeof(Raw)*8);
        std::string bits(Width, '0');
        if (!(replay && drive)) for (unsigned i = 0; i < Width; ++i) {
            bool bit;
            if constexpr (native) bit = (Raw(value) >> i) & 1U;
            else bit = value.get_bit(i);
            if (bit) bits[Width - 1 - i] = '1';
        }
        if (key.compare(0, 6, "query.") == 0) {
            queries.emplace_back(key, std::move(bits));
            return;
        }
        flushQueries();
        auto saved = exchange(key, bits, drive);
        if constexpr (!std::is_const_v<T>) {
            if (drive && replay) {
                if constexpr (native) {
                    Raw raw = 0;
                    for (char bit : saved) raw = (raw << 1) | (bit == '1');
                    value = static_cast<T>(raw);
                } else {
                    for (unsigned i = 0; i < Width; ++i) value.set_bit(i, saved[Width-1-i] == '1');
                }
            }
        }
    }
};
} // namespace vuljournal
