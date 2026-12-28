#pragma once

#include "configlib.h"

namespace vulcomponent {

struct SpecId { uint32_t value; };
struct DefinitionId { uint32_t value; auto operator<=>(const DefinitionId &) const = default; };

enum class BodyKind { NativeVul, ExternalSV, CppModel };

// Frozen before scheduling. No instance coordinates, clocks or runtime state.
struct Definition {
    SpecId spec;
    DefinitionId id;
    BodyKind body = BodyKind::NativeVul;
    string origin, provider;
    string rtl_module;
    VulStaticConfigLib rtl_parameters;
    map<string, string> pins;
    // A fixed SV port list can contain pins pruned by VUL WHEN.
    struct InactivePin { bool input, array; };
    map<string, InactivePin> inactive_pins;
    map<string, vector<string>> calls, combinational;
    bool legacy = false;
    bool external() const { return body == BodyKind::ExternalSV; }
};

// Shared between the Verilator ABI check and synthesized project wiring.
bool isSvTie(const string &value);
string mappedSvPin(const Definition &, const string &pin);
vector<string> svInstance(const Definition &, const string &instance, vector<string> bindings);
}
