#pragma once

#include "model.hpp"

#include <functional>

namespace vulir {

// Optional, higher precision compiler debug data (byte columns in C++ code).
// It is safe to drop this table and all origins before building a document.
struct SourceInfo {
    string file;
    std::map<string, Position> declarations;
    std::map<string, vector<Position>> code;
    vector<Position> actuals;
};

struct Environment {
    std::map<string, SourceInfo> sources; // unit id -> debug data
    std::map<string, string> assets;       // asset slot -> build resource
    std::map<string, vector<string>> simulation_headers; // package C++ dependencies by unit
    string project_dir;
};

struct Design {
    Document document;
    Environment environment;
};

struct UnitView {
    const Unit &unit;
    const Environment &environment;
    const SourceInfo &source() const {
        static const SourceInfo empty;
        auto found = environment.sources.find(unit.id);
        return found == environment.sources.end() ? empty : found->second;
    }
};

// Resolved views must remain valid for the whole build. The provider owns
// its units, including any source locations and asset bindings.
using UnitLookup = std::function<optional<UnitView>(const string &)>;
enum class FileRole { Module, Header, Harness, Interface, Preview, Implementation };
} // namespace vulir
