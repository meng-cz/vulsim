#pragma once

#include "input.hpp"
#include "validate.hpp"

#include <algorithm>
#include <filesystem>

namespace vulir::binding {
namespace fs = std::filesystem;

// These role names are a host protocol. Keep the FileRole ordinals used in
// older BuildSnapshots independent of their spelling here.
inline string roleName(FileRole role) {
    switch (role) {
        case FileRole::Header: return "header";
        case FileRole::Interface: return "interface";
        case FileRole::Preview: return "preview";
        case FileRole::Module: return "module";
        case FileRole::Implementation: return "implementation";
        default: return "harness";
    }
}

inline FileRole parseRole(const string &role) {
    for (auto kind : {FileRole::Header, FileRole::Interface, FileRole::Preview,
                      FileRole::Module, FileRole::Implementation})
        if (roleName(kind) == role) return kind;
    raiseDiagnostic(failure(ErrorCode::IR_IMPORT,"Expected a package unit role, got " + role,"/role"));
}

inline bool digest(const string &value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == string::npos;
}

inline bool fileName(const string &value) {
    return !value.empty() && value.find_first_of("\\:\"") == string::npos &&
           std::none_of(value.begin(),value.end(),[](unsigned char c) { return c < 32 || c == 127; });
}

inline bool relativePath(const string &value) {
    fs::path path(value);
    return fileName(value) && path.is_relative() && path.has_filename() && *path.begin() != ".." &&
           value != "." && path.lexically_normal().generic_string() == value;
}

// Both arguments have already been resolved to absolute paths. Containment
// must not depend on whether a host filename is a valid logical name.
inline bool inside(const fs::path &directory, const fs::path &file) {
    auto path = file.lexically_relative(directory);
    return !path.empty() && *path.begin() != "..";
}

struct Identity {
    string package;
    FileRole role;
    string name, source, implementation, semanticKey;
    auto operator<=>(const Identity &) const = default;

    string label() const {
        return package + " " + roleName(role) + " " + name + " (" + source + ")" +
            (implementation.empty() ? "" : " implementation=" + implementation) +
            (semanticKey.empty() ? "" : " semanticKey=" + semanticKey);
    }

    void check(bool condition, const string &path, const string &reason,
               ErrorCode error = ErrorCode::IR_IMPORT) const {
        if (!condition) raiseDiagnostic(failure(error,label()+": "+reason,path));
    }

    // Source references may use ./ and ../ relative to this unit. Check
    // raw segments before normalization, then enforce the package boundary.
    // Selection resolves the original spelling against declared support files.
    bool resourcePath(const string &name) const {
        const fs::path path(name);
        if (!fileName(name) || !path.is_relative() || path.generic_string() != name ||
            !path.has_filename() || path.filename() == "." || path.filename() == "..") return false;
        return relativePath((fs::path(source).parent_path() / path).lexically_normal().generic_string());
    }

    void validate() const {
        check(validName(package),"/package","Invalid package name");
        check(role != FileRole::Harness,"/role","A harness cannot be a package unit");
        check(relativePath(source),"/source","Expected a normalized package-relative path");
        const auto path = fs::path(source);
        check(path.extension() == (role == FileRole::Header ? ".uh" : ".vul"),
              "/source","Source extension does not match the role");
        const bool module = role == FileRole::Module || role == FileRole::Preview;
        check(validName(name) && (module && !implementation.empty() ? path.stem() == name : package == name),
              "/name","Use the package name or the private module name");
        check(module || (role == FileRole::Implementation) == !implementation.empty(),
              "/implementation","Only an implementation or private module uses an implementation ID");
        if (module && implementation.empty())
            check(source == package + ".vul","/implementation","Private modules require an implementation ID");
        if (!semanticKey.empty()) {
            check(digest(semanticKey),"/semanticKey","Expected a lowercase SHA-256 key");
            check(!implementation.empty() || role == FileRole::Interface,
                  "/semanticKey","Only dynamic units use a semantic key");
            if (role == FileRole::Interface)
                check(source == "described/" + semanticKey + ".vul",
                      "/semanticKey","Expected described/<semanticKey>.vul and the matching request key");
        }
    }

    void validateUnit(const Document &doc) const {
        check(!doc.entry,"/document/entry","Package units cannot have an entry",ErrorCode::IR_ENTRY);
        check(doc.units.size() == 1,"/document/units","Expected exactly one unit");
        const auto &unit = doc.units.front();
        const auto kind = role == FileRole::Header ? "header" :
                          role == FileRole::Interface ? "component_interface" : "module";
        check(unit.kind == kind,"/document/units/0/kind","Wrong unit kind for role");
        check(role == FileRole::Header ? unit.name.empty() : unit.name == name,
              "/document/units/0/name","Unit name does not match binding");
        vulir::validateSourceUnit(unit,label(),role == FileRole::Implementation,&doc.origins);
    }
};
} // namespace vulir::binding
