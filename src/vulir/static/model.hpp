#pragma once

#include <json/json.hpp>
#include <charconv>
#include <compare>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string_view>

namespace vulir {
namespace statics {
using Blobs = std::map<std::string,std::string>; // SHA-256 -> contents
}


// IDs are local to a snapshot. A definition ID cannot index an instance table.
template<char Kind>
struct StaticId {
    static_assert(Kind == 'I' || Kind == 'D' || Kind == 'T' || Kind == 'C' || Kind == 'F');
    uint32_t index;

    static StaticId parse(std::string_view text) {
        if (text.size() < 2 || text.front() != Kind || (text.size() > 2 && text[1] == '0'))
            throw std::invalid_argument("Invalid static ID");
        uint32_t n;
        auto [end, error] = std::from_chars(text.data()+1, text.data()+text.size(), n);
        if (error != std::errc{} || end != text.data()+text.size())
            throw std::invalid_argument("Invalid static index");
        return {n};
    }
    auto operator<=>(const StaticId &) const = default;
};
using StaticInstanceId = StaticId<'I'>;
using StaticDefinitionId = StaticId<'D'>;
using StaticTypeId = StaticId<'T'>;
using StaticClockId = StaticId<'C'>;
using StaticFileId = StaticId<'F'>;

template<char Kind>
uint32_t staticIndex(const nlohmann::json &value) {
    return StaticId<Kind>::parse(value.get_ref<const std::string &>()).index;
}

// Strongly typed views for traversing relationships without spelling JSON
// keys or parsing ID strings at the call site. Each view borrows its row.
template<char Kind> struct StaticRow;

template<> struct StaticRow<'I'> {
    const nlohmann::json &record;
    StaticDefinitionId definition() const { return {staticIndex<'D'>(record.at("definition"))}; }
    StaticClockId clock() const { return {staticIndex<'C'>(record.at("clock"))}; }
    uint32_t variant() const { return record.at("variant").get<uint32_t>(); }
    size_t childCount() const { return record.at("children").size(); }
    StaticInstanceId child(size_t i) const {
        return {staticIndex<'I'>(record.at("children").at(i).at("instance"))};
    }
};

template<> struct StaticRow<'D'> {
    const nlohmann::json &record;
    const std::string &module() const { return record.at("module").get_ref<const std::string &>(); }
    const std::string &implementation() const {
        return record.at("implementation").at("kind").get_ref<const std::string &>();
    }
};

template<> struct StaticRow<'T'> {
    const nlohmann::json &record;
    const std::string &name() const { return record.at("name").get_ref<const std::string &>(); }
    uint32_t bits() const { return record.at("bits").get<uint32_t>(); }
    bool isSigned() const { return record.at("signed").get<bool>(); }
};

template<> struct StaticRow<'C'> {
    const nlohmann::json &record;
    bool source() const { return record.at("kind") == "source"; }
    StaticClockId parent() const { return {staticIndex<'C'>(record.at("parent"))}; }
};

template<> struct StaticRow<'F'> {
    const nlohmann::json &record;
    const std::string &path() const { return record.at("path").get_ref<const std::string &>(); }
    const std::string &role() const { return record.at("role").get_ref<const std::string &>(); }
    const std::string &digest() const { return record.at("digest").get_ref<const std::string &>(); }
    bool executable() const { return record.at("executable").get<bool>(); }
};

// A borrowed read-only view of a validated table. References and iterators
// remain valid for the lifetime of the owning StaticProject.
template<char Kind>
class StaticTable {
    const nlohmann::json &rows_;
    explicit StaticTable(const nlohmann::json &rows) : rows_(rows) {}
    friend class StaticProject;
public:
    StaticRow<Kind> row(StaticId<Kind> id) const { return {at(id)}; }
    std::size_t size() const { return rows_.size(); }
    bool empty() const { return rows_.empty(); }
    auto begin() const { return rows_.cbegin(); }
    auto end() const { return rows_.cend(); }
    const nlohmann::json &at(StaticId<Kind> id) const { return rows_.at(id.index); }
    const nlohmann::json &at(std::string_view id) const { return at(StaticId<Kind>::parse(id)); }
};

class StaticProject;
namespace statics { StaticProject decodeProject(nlohmann::json wire); }

// The normalized records own their data. Every Code contains decoded text.
class StaticProject {
    using Json = nlohmann::json;
    Json value_;
    explicit StaticProject(Json value) : value_(std::move(value)) {}
    friend class StaticSnapshot;
    friend StaticProject statics::decodeProject(Json);
public:
    const Json &records() const { return value_; }
    StaticInstanceId top() const { return {0}; }
    StaticTable<'I'> instances() const { return StaticTable<'I'>(value_.at("instances")); }
    StaticTable<'D'> definitions() const { return StaticTable<'D'>(value_.at("definitions")); }
    StaticTable<'T'> types() const { return StaticTable<'T'>(value_.at("types")); }
    StaticTable<'C'> clocks() const { return StaticTable<'C'>(value_.at("clocks")); }
    StaticTable<'F'> files() const { return StaticTable<'F'>(value_.at("files")); }
    const Json &target() const { return value_.at("target"); }
    const Json &globals() const { return value_.at("globals"); }
    const Json &execution() const { return value_.at("execution"); }
    const Json &inputs() const { return value_.at("inputs"); }
    const Json *driver() const { return value_.contains("driver") ? &value_.at("driver") : nullptr; }
};
} // namespace vulir
