#pragma once
#include "commands.hpp"
#include "diagnostic.hpp"
#include "kinds.hpp"
#include <memory>
#include <set>
#include <typeindex>

namespace vulir {
struct FieldSpec {
    string key, type, path;
    bool writable = true, formatRequired = false;
    string syntax;
    vector<string> values, aliases;
    bool readable = true;
};
struct KindSpec {
    string name;
    bool unit;
    unsigned scopes;
    vector<ChildList> children;
    vector<FieldSpec> fields;
    const FieldSpec *canonicalField(const string &key) const;
    // Read projections additionally accept aliases.
    const FieldSpec *field(const string &key) const;
};
const vector<KindSpec> &describeKinds();
const KindSpec &describeKind(const string &kind);

struct ParameterSpec { string name, type; optional<string> defaultValue; };
struct OperationSpec {
    std::type_index type;
    string name;
    vector<ParameterSpec> parameters;
    string result;
    bool readOnly, batchable, described = true;
};
vector<OperationSpec> describeOperations();
struct Capability { string name; bool available, mayReadFiles, mayRunGenerators, implemented = true; };
// Link interfaces provide these flags to each consumer independently.
static inline vector<Capability> describeCapabilities() {
    vector<Capability> result{{"model",true,false,false},{"core",false,true,true},
        {"simgen",false,true,true},{"rtlgen",false,true,true},{"synthesis",false,false,false,false}};
#ifdef VULIR_LINK_CORE
    result[1].available = true;
#endif
#ifdef VULIR_LINK_SIM
    result[2].available = true;
#endif
#ifdef VULIR_LINK_RTL
    result[3].available = true;
#endif
    return result;
}

template<class T> struct ReadResult {
    Diagnostic status;
    uint64_t revision;
    optional<T> value;
    bool ok() const { return status.ok(); }
};
enum class FieldState { NotApplicable, Unset, Present };
struct ProjectedField {
    FieldState state = FieldState::NotApplicable;
    optional<FieldValue> value;
};
using StrictRows = vector<std::map<string, ProjectedField>>;

class Project;
class NodeBuilder {
public:
    explicit NodeBuilder(const Project &);
    ReadResult<string> addRegister(string parent, string name, string type, string id = {});
    ReadResult<string> addParameter(string parent, string name, string expression, string id = {});
    ReadResult<string> addInstance(string parent, string module, string name, string id = {});
    ReadResult<string> connect(string parent, optional<Endpoint>, optional<Endpoint>, string id = {},
                               LocalTarget target = LocalTarget::Infer);
    ReadResult<string> connectAsync(string parent, optional<AsyncRef>, optional<AsyncRef>, string id = {});
    vector<const VulOperation *> commands() const;
    uint64_t baseRevision() const { return base_; }
private:
    uint64_t base_;
    std::set<string> taken_;
    vector<std::unique_ptr<VulOperation>> commands_;
    template<class Make> ReadResult<string> add(string base, string id, Make make);
};
} // namespace vulir
