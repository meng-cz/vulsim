#pragma once

#include "model.hpp"

#include <functional>
#include <stdexcept>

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
    std::map<string, string> discover; // Only bare filenames imported by VulCPP.
};

struct Design {
    Document document;
    Environment environment;
};

struct UnitView {
    const Unit &unit;
    const Environment &environment;
    const Document *document = nullptr;
    const SourceInfo &source() const {
        static const SourceInfo empty;
        auto found = environment.sources.find(unit.id);
        return found == environment.sources.end() ? empty : found->second;
    }
};

// Copy borrowed provider results before another call can invalidate them.
struct UnitBundle {
    string provider;
    Design design;
    std::size_t selected = 0;
    static UnitBundle own(string provider, UnitView view) {
        UnitBundle result{std::move(provider)};
        result.design.environment = view.environment;
        if (!view.document) {
            result.design.document.units.push_back(view.unit);
            return result;
        }
        result.design.document = *view.document;
        for (const auto &unit : view.document->units) {
            if (unit.id == view.unit.id) return result;
            ++result.selected;
        }
        throw std::invalid_argument("Missing provider unit " + view.unit.id);
    }
    UnitView view() const {
        return {design.document.units.at(selected), design.environment, &design.document};
    }
};

// The provider owns the returned view until the next lookup. Core copies it.
using UnitLookup = std::function<optional<UnitView>(const string &)>;
enum class FileRole { Module, Header, Harness, Interface, Preview, Implementation };
} // namespace vulir
