#include "validation_error.hpp"
#include "location_error.hpp"
#include "navigation.hpp"

namespace vulir {
using detail::ValidationError;
using enum ErrorCode;
using std::to_string;

Diagnostic failure(ErrorCode code, string message, string path, string unit_id, string node_id) noexcept {
    Diagnostic d{code, std::move(message), std::move(path), std::move(unit_id), std::move(node_id)};
    if (code == ErrorCode::IR_SEMANTIC || code == ErrorCode::IR_UNREACHABLE) d.phase = Phase::Semantics;
    if (code == ErrorCode::IR_GENERATION || code == ErrorCode::IR_IO) d.phase = Phase::Generation;
    return d;
}

namespace {
// The elaborator already records the innermost declaration or binding as
// a context frame. Human-readable exception messages contain arbitrary code.
Location contextLocation(const Document &doc, const VulException &error) {
    const auto &stack = error.getContext();
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        for (std::string_view prefix : {"VULIR ", "binding interface ", "binding "}) {
            if (!it->starts_with(prefix)) continue;
            auto tail = std::string_view(*it).substr(prefix.size());
            auto loc = locate(doc, string(tail.substr(0, tail.find(' '))));
            if (!loc.path.empty()) return loc;
            break;
        }
    }
    return {};
}

Diagnostic structuralDiagnostic(const Document &doc, const ValidationError &error) {
    Diagnostic result = error.detail;
    if (!result.sourceKey.empty()) return result;
    if (result.path.empty() && result.unit_id.empty()) {
        auto location = contextLocation(doc, error);
        result.path = std::move(location.path);
        result.unit_id = std::move(location.unit_id);
        result.node_id = std::move(location.node_id);
        return result;
    }
    if (!result.unit_id.empty() && !result.path.starts_with("/units/")) {
        for (size_t i = 0; i < doc.units.size(); ++i) {
            if (doc.units[i].id != result.unit_id) continue;
            const auto base = "/units/" + to_string(i);
            result.path = base + result.path;
            for (auto &related : result.related) related = base + related;
            break;
        }
    }
    constexpr std::string_view origins = "/origins/";
    if (result.path.starts_with(origins)) {
        const auto tail = std::string_view(result.path).substr(origins.size());
        auto owner = locate(doc, string(tail.substr(0, tail.find('/'))));
        result.unit_id = std::move(owner.unit_id);
        result.node_id = std::move(owner.node_id);
        return result;
    }
    if (result.path.starts_with("/units/")) {
        // Match the longest whole-element prefix, including for duplicate
        // IDs where a lookup by identifier would be ambiguous.
        size_t depth = 0;
        visitElements(doc, [&](const Location &loc) {
            const auto size = loc.path.size();
            if (size > depth && result.path.starts_with(loc.path) &&
                (size == result.path.size() || result.path[size] == '/')) {
                result.unit_id = loc.unit_id;
                result.node_id = loc.node_id;
                depth = size;
            }
        });
    }
    return result;
}
} // namespace

[[noreturn]] void raiseDiagnostic(Diagnostic error) {
    throw ValidationError(std::move(error));
}

[[noreturn]] void rethrowWithSource(const SourceRef &source, const string &suffix) {
    // An external unit alone is enough to rule out local ID lookup.
    if (source.nodeId.empty() && source.sourceKey.empty()) throw;
    try {
        throw;
    } catch (const LocatedError &) {
        throw;
    } catch (ValidationError &error) {
        auto &d = error.detail;
        if (!source.sourceKey.empty() && d.sourceKey.empty() && d.unit_id.empty()) {
            d.sourceKey = source.sourceKey;
            d.unit_id = source.unitId;
            d.node_id = source.nodeId;
        }
        throw;
    } catch (const VulException &e) {
        throw LocatedError(e,source,suffix);
    } catch (const std::out_of_range &e) {
        throw LocatedError(VulException(e.what()),source,suffix);
    }
}

Diagnostic diagnose(const Document &doc, const std::exception &error, ErrorCode fallback) noexcept {
    try {
        if (auto located = dynamic_cast<const LocatedError *>(&error)) {
            const auto &ref = located->source;
            string base;
            if (ref.sourceKey.empty()) {
                auto owner = locate(doc,ref.nodeId);
                if (owner.unit_id==ref.unitId) base = owner.path;
            }
            auto result = failure(fallback,error.what(),base+located->suffix,ref.unitId,ref.nodeId);
            for (const auto &path : located->related) result.related.push_back(base+path);
            result.sourceKey = ref.sourceKey;
            return result;
        }
        if (auto detail = dynamic_cast<const ValidationError *>(&error)) {
            auto result = structuralDiagnostic(doc, *detail);
            if (result.phase == Phase::Operation) {
                if (fallback == IR_SEMANTIC) result.phase = Phase::Semantics;
                if (fallback == IR_GENERATION || fallback == IR_IO) result.phase = Phase::Generation;
            }
            return result;
        }
        Location owner;
        if (auto legacy = dynamic_cast<const VulException *>(&error))
            owner = contextLocation(doc, *legacy);
        return failure(fallback, error.what(), std::move(owner.path),
                       std::move(owner.unit_id), std::move(owner.node_id));
    } catch (...) {
        return failure(IR_INTERNAL, {});
    }
}
} // namespace vulir
