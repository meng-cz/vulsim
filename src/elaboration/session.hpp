#pragma once

#include "component/generator.hpp"
#include "vulir/input.hpp"
#include "definition.hpp"
#include "module/declaration.hpp"
#include "instance_selector.hpp"
#include "module/instance.hpp"
#include <functional>

struct VulStaticProject;
enum class VulComponentBackend;

namespace vulir::detail { struct Archive; }
namespace vulcomponent {

namespace fs = std::filesystem;
using Instance = VulStaticModuleInstance;
using PackagePtr = shared_ptr<const Package>;
using SelectionPtr = shared_ptr<const Selection>;
using vulir::UnitView;
using vulir::FileRole;

// Source is a lexical scope, not a property inherited by every descendant.
// Only explicitly declared private files share a selected implementation.
struct Source {
    string name;
    fs::path file;
    PackagePtr package;
    SelectionPtr owner;
    // Nonempty only for ancestors of an instance-specific override. This
    // differentiates local elaboration, never package or generator identity.
    string override_path;
    std::optional<UnitView> unit;
    string identity() const;
};

Json describeInterface(const Instance &, const VulStaticBundleLib &, const Package *);
Json describeParameters(UnitView);
void bindExternal(Instance &, Definition &, const Json &, const Selection &);
void bindModel(Instance &, const Definition &, const Selection &, const vector<VulParameterSchema> &);
Json svPins(const Json &spec);
void bindSVShapes(Definition &, const Implementation &, const Json &);
void validateSV(const Instance &, const Definition &, const Json &request, const Selection &);
void checkExternalNames(const VulStaticProject &);
void checkDependencies(const Instance &);

class BuildSession {
    VulStaticProject &project;
    const Imports &imports;
    vulir::UnitLookup lookup;
    PackageReader read_package;
    vulir::detail::Archive *archive;
    std::map<std::tuple<string, string, FileRole, string, string>, vulir::Design> package_units;
    UnitView packageUnit(const string &, const fs::path &, FileRole, const Selection * = nullptr,
                         const string &semanticKey = {});
    BuildTarget target;
    const InstanceSelector selector;
    Generators generators;
    std::set<string> headers;
    std::map<string, std::set<const Implementation *>> used;
    struct Draft {
        fs::path public_file;
        VulBoundModule module;
        string semanticKey;
    };
    using ParseKey = std::tuple<string, VulArguments, bool, string>;
    std::map<ParseKey, Draft> drafts;
    std::vector<string> stack;
    struct Specialization {
        shared_ptr<const Definition> definition;
        SelectionPtr selection;
        shared_ptr<const VulBoundModule> body;
        Json description;
    };
    std::map<string, SpecId> specs;
    std::map<string, Specialization> definitions;
    std::map<ParseKey, std::map<string, const Specialization *>> memo;
    std::map<const Draft *, Instance> prototypes;
    std::map<DefinitionId,const Specialization *> descriptions;
    void bindInstance(const Source &, const Draft &, Instance &, const VulArguments &);
    Json instances = Json::array();
    std::map<string,string> trace_files;
    Json bindingTrace(const Json &, const VulBindings &, const VulArguments &) const;
    size_t count = 0;
    bool test_component_seen = false;
    std::optional<VulArgumentExpressions> cli_inputs;
    const VulArgumentExpressions &inputs(const Package &);
    void expand(Instance &, const VulArguments &);
    Source resolve(const string &, const SelectionPtr &);
    VulBindingContext context(const Source &, const VulArguments &, const SelectionPtr &);
    const Draft &parse(const Source &, const VulArguments &, bool preview);
    void instantiate(Instance &, const VulBoundModule &);
    Json freeze(const Source &, const Instance &);
    const Specialization &specialize(const Source &, const Draft &, const VulArguments &, Instance &);
public:
    BuildSession(VulStaticProject &, const Imports &, VulComponentBackend,
                 vulir::UnitLookup lookup = {}, PackageReader reader = {}, vulir::detail::Archive *archive = nullptr);
    UnitView publicUnit(const Package &, const fs::path & = {}, const string &semanticKey = {});
    PackagePtr load(const string &);
    uint32_t elaborate(const shared_ptr<Instance> &, const VulArguments &, const string &library = {});
    void collect();
    void finish();
    Json stub(const string &name);
    Json inspect(const string &, bool explain, bool materialize,
                 const fs::path &output = {}, const std::function<void(const Instance &)> &validate = {});
    Json stats() const;
};
} // namespace vulcomponent
