// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "apiinline/utils.hpp"
#include <charconv>
#include <climits>
#include <functional>
#include <map>
#include <optional>
#include <set>

namespace vulmodule::detail {

// The host action can contain any VUL resource or callback. Inspect its
// structured control flow before lowering those APIs. An opaque expression
// admits both outcomes. Each input path has exactly one of three states.
class EntryFlow {
    using Tokens = apiinline::TokenRange;
    using Paths = unsigned;
    static constexpr Paths blocked = 1, ready = 2, pushed = 4, all = blocked | ready | pushed;
    struct Outcomes { Paths yes = all, no = all; };
    using Aliases = std::map<string, Outcomes>;
    struct Jumps {
        Paths *breaks = nullptr, *continues = nullptr;
        Paths dispatch = 0;
        bool *hasDefault = nullptr;
    };

    Tokens tokens;
    const string &pipe;
    const std::set<size_t> &sites;
    const std::function<void(size_t, string)> fail;
    std::set<size_t> visited;

    string at(size_t i) const { return i < tokens.size() ? tokens[i].spelling : ""; }

    size_t close(size_t i) const {
        const auto open = at(i);
        int end = apiinline::findMatching(tokens, i, open, open == "(" ? ")" : open == "[" ? "]" : "}");
        if (end < 0) fail(i, "E_SP_ENTRY: unmatched delimiter in pushnext action");
        return end;
    }
    size_t find(size_t i, size_t end, const string &stop) const {
        for (; i < end && at(i) != stop; ++i)
            if (at(i) == "(" || at(i) == "[" || at(i) == "{") i = close(i);
        return i;
    }

    Outcomes condition(size_t i, size_t end, const Aliases &aliases) const {
        while (i < end && at(i) == "(" && close(i) + 1 == end) { ++i; --end; }
        if (i >= end) return {};
        // Split only top-level Boolean operators. In particular a trailing
        // comma, assignment, or ternary can discard a preceding check.
        size_t split = end;
        for (size_t j = i; j < end; ++j) {
            const auto s = at(j);
            if (s == "(" || s == "[" || s == "{") j = close(j);
            else if (s == "?" || s == "," || s == ";" || s == "or_eq" || s == "and_eq" || s == "xor_eq" ||
                     (s.ends_with('=') && s != "==" && s != "!=" && s != "<=" && s != ">=")) return {};
            else if (s == "||" || s == "or" || ((s == "&&" || s == "and") && split == end)) split = j;
        }
        if (split != end) {
            auto lhs = condition(i, split, aliases), rhs = condition(split+1, end, aliases);
            if (at(split) == "||" || at(split) == "or") return {lhs.yes | rhs.yes, lhs.no & rhs.no};
            return {lhs.yes & rhs.yes, lhs.no | rhs.no};
        }
        if (i + 2 < end && (at(end-1) == "true" || at(end-1) == "false") &&
            (at(end-2) == "==" || at(end-2) == "!=")) {
            auto value = condition(i, end-2, aliases);
            if ((at(end-2) == "==") != (at(end-1) == "true")) std::swap(value.yes, value.no);
            return value;
        }
        if (at(i) == "!" || at(i) == "not") {
            auto value = condition(i+1, end, aliases);
            return {value.no, value.yes};
        }
        if (end == i+5 && at(i) == pipe && at(i+1) == "." && at(i+2) == "can_push" &&
            at(i+3) == "(" && at(i+4) == ")") return {ready | pushed, blocked};
        if (end == i+1) {
            if (at(i) == "true" || at(i) == "1") return {all, 0};
            if (at(i) == "false" || at(i) == "0") return {0, all};
            if (auto it = aliases.find(at(i)); it != aliases.end()) return it->second;
        }
        return {};
    }

    // Only a local immutable Boolean can carry a readiness fact. A nested
    // declaration must never borrow that fact from an outer declaration.
    void declaration(size_t i, size_t end, Aliases &aliases, bool test = false) const {
        size_t init = find(i, end, "=");
        if (test && init == end && find(i, end, "{") == end) return;
        // Conservatively forget all possible declarators, including reference
        // and parenthesized declarators. Initializer operands remain visible.
        if (find(i, end, ",") < end) init = end;
        for (size_t j = i; j < init; ++j) aliases.erase(at(j));
        if (i + 4 >= end) return;
        auto type = [](const string &s) { return s == "bool" || s == "auto"; };
        if (!((at(i) == "const" && type(at(i+1))) || (type(at(i)) && at(i+1) == "const"))) return;
        if (tokens[i+2].kind != CXToken_Identifier) return;
        if (at(i+3) == "=") aliases[at(i+2)] = condition(i+4, end, aliases);
        else if ((at(i+3) == "{" || at(i+3) == "(") && close(i+3) == end-1)
            aliases[at(i+2)] = condition(i+4, end-1, aliases);
    }

    Outcomes testCondition(size_t first, size_t end, Aliases &aliases) const {
        declaration(first, end, aliases, true);
        if (at(first) == "const") ++first;
        if (first+3 < end && (at(first) == "bool" || at(first) == "auto") &&
            tokens[first+1].kind == CXToken_Identifier && at(first+2) == "=")
            first += 3;
        return condition(first, end, aliases);
    }

    // A simple counted loop with no counter mutation has no back edge after
    // its last iteration. Other loops use the fixed point below.
    bool singleTrip(size_t first, size_t last, size_t body, size_t tail) const {
        if (last != first+11 || at(first+2) != "=" || at(first+4) != ";" || at(first+8) != ";") return false;
        auto type = at(first);
        if (type != "unsigned" && type != "int" && type != "uint32_t" && type != "int32_t" && type != "auto")
            return false;
        auto index = at(first+1);
        if (at(first+5) != index) return false;
        if ((at(first+9) != "++" || at(first+10) != index) &&
            (at(first+9) != index || at(first+10) != "++")) return false;
        auto literal = [&](size_t position) -> std::optional<int> {
            string s = at(position);
            if (s.ends_with('U') || s.ends_with('u')) s.pop_back();
            if (s.empty() || (s.size() > 1 && s.front() == '0')) return {};
            int n;
            auto [p, ec] = std::from_chars(s.data(), s.data()+s.size(), n);
            if (ec != std::errc{} || p != s.data()+s.size()) return {};
            return n;
        };
        auto initial = literal(first+3), bound = literal(first+7);
        if (!initial || !bound) return false;
        const auto op = at(first+6);
        if (op == "<" || op == "!=") {
            if (*bound - *initial != 1) return false;
        } else if ((op != "<=" && op != "==") || *bound != *initial || *initial == INT_MAX) return false;
        for (size_t j = body; j < tail; ++j) {
            if (at(j) != index) continue;
            // Permit a direct by-value argument, never an alias or a call to
            // another method that might mutate the counter by reference.
            if (j < 4 || !sites.contains(j-4) || at(j+1) != ")") return false;
        }
        return true;
    }

    Paths statement(size_t &i, Paths paths, Aliases &aliases, Jumps jumps) {
        while (true) {
            if (at(i) == "[" && at(i+1) == "[") { i = close(i)+1; continue; }
            if (at(i) != "case" && at(i) != "default") break;
            // Both direct dispatch and fallthrough can reach this label.
            if (at(i) == "default" && jumps.hasDefault) *jumps.hasDefault = true;
            paths |= jumps.dispatch;
            i = find(i+1, tokens.size(), ":") + 1;
        }
        if (at(i) == "{") {
            auto nested = aliases;
            ++i;
            while (i < tokens.size() && at(i) != "}") paths = statement(i, paths, nested, jumps);
            ++i;
            return paths;
        }
        auto kind = at(i);
        if (kind == "if" || kind == "switch" || kind == "while" || kind == "for" || kind == "do") {
            auto nested = aliases;
            size_t start = ++i, end = i;
            if (kind != "do") {
                if (at(i) == "constexpr") ++i;
                if (at(i) != "(") fail(i-1, "E_SP_ENTRY: expected a condition before pushnext");
                end = close(i);
                start = i+1;
                i = end+1;
            }
            if (kind == "if" || kind == "switch") {
                auto init = find(start, end, ";");
                if (init < end) {
                    declaration(start, init, nested);
                    start = init+1;
                }
                if (kind == "switch") {
                    declaration(start, end, nested, true);
                    Paths exits = 0;
                    bool hasDefault = false;
                    Paths tail = statement(i, 0, nested, {&exits, jumps.continues, paths, &hasDefault});
                    return exits | tail | (hasDefault ? 0 : paths);
                }
                auto test = testCondition(start, end, nested);
                auto thenScope = nested;
                auto yes = statement(i, paths & test.yes, thenScope, jumps);
                auto no = paths & test.no;
                if (at(i) == "else") { ++i; no = statement(i, no, nested, jumps); }
                return yes | no;
            }
            const size_t header = start;
            if (kind == "for") {
                size_t semicolon = find(start, end, ";");
                declaration(start, semicolon, nested);
                if (semicolon < end) {
                    start = semicolon + 1;
                    end = find(start, end, ";");
                }
            }
            auto test = testCondition(start, end, nested);
            const size_t body = i;
            Paths exits = 0;
            // Iterate until the back edge contributes no new state. In
            // particular an executed push can reach the same site again.
            while (true) {
                i = body;
                auto scope = nested;
                Paths back = 0;
                Paths enter = kind == "do" ? paths : paths & test.yes;
                Paths tail = statement(i, enter, scope, {&exits, &back, jumps.dispatch, jumps.hasDefault});
                back |= tail;
                if (kind == "do") {
                    if (at(i) != "while" || at(i+1) != "(") fail(body-1, "E_SP_ENTRY: invalid do-while");
                    auto last = close(i+1);
                    test = condition(i+2, last, nested);
                    i = last+2;
                    exits |= back & test.no;
                    back &= test.yes;
                } else if (kind == "for" && singleTrip(header, body-1, body, i)) {
                    return exits | back;
                } else exits |= paths & test.no;
                if (!(back & ~paths)) return exits;
                paths |= back;
            }
        }
        auto first = i;
        const size_t end = find(i, tokens.size(), ";");
        i = end+1;
        if (kind == "return") return 0;
        if (kind == "break" && jumps.breaks) { *jumps.breaks |= paths; return 0; }
        if (kind == "continue" && jumps.continues) { *jumps.continues |= paths; return 0; }
        if (sites.contains(first)) {
            visited.insert(first);
            if (paths & blocked) fail(first, "E_SP_ENTRY: pushnext requires a dominating can_push() check");
            if (paths & pushed) fail(first, "E_SP_ENTRY: multiple pushnext calls on one path");
            return paths ? pushed : 0;
        }
        declaration(first, end, aliases);
        return paths;
    }

public:
    EntryFlow(Tokens tokens, const string &pipe, const std::set<size_t> &sites,
              std::function<void(size_t, string)> fail)
        : tokens(tokens), pipe(pipe), sites(sites), fail(std::move(fail)) {}

    bool authorizes() const {
        return tokens.size() > 2 && at(0) == "return" && at(tokens.size()-1) == ";" &&
               !(condition(1, tokens.size()-1, {}).yes & blocked);
    }

    void check(bool authorized) {
        for (size_t i = 0; i < tokens.size(); ++i)
            if (at(i) == "goto") fail(i, "E_SP_ENTRY: goto in a pushnext action");
        Aliases aliases;
        Paths paths = authorized ? ready : blocked | ready;
        for (size_t i = 0; i < tokens.size();) paths = statement(i, paths, aliases, {});
        for (auto site : sites)
            if (!visited.contains(site)) fail(site, "E_SP_ENTRY: pushnext must be a direct action statement");
    }
};

} // namespace vulmodule::detail
