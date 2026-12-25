#pragma once
#include "source_ref.hpp"
#include "errormsg.hpp"
#include <stdexcept>
#include <utility>
#include <vector>

namespace vulir {
struct LocatedError : VulException {
    SourceRef source;
    string suffix;
    std::vector<string> related;
    LocatedError(const VulException &e, SourceRef source, string suffix)
        : VulException(e), source(std::move(source)), suffix(std::move(suffix)) {}
};

// Called from a catch block. Keep the innermost source and any typed diagnostic.
[[noreturn]] void rethrowWithSource(const SourceRef &source, const string &suffix={});

template<class F> decltype(auto) withSource(const SourceRef &source, const string &suffix, F action) {
    try {
        return action();
    } catch (...) {
        rethrowWithSource(source,suffix);
    }
}
// A constraint on both endpoints belongs to the connection itself.
template<class F> void withEndpoints(const SourceRef &source, F action, bool async=false) {
    try {
        withSource(source,{},action);
    } catch (LocatedError &error) {
        if (error.suffix.empty() && error.source==source)
            error.related = {async ? "/left" : "/from",async ? "/right" : "/to"};
        throw;
    }
}
} // namespace vulir
