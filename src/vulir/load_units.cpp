#include "editor_internal.hpp"

namespace vulir {
namespace {
string reserve(std::set<string> &used,const string &key) {
    if (!validId(key)) raiseDiagnostic(failure(ErrorCode::IR_ID,"Invalid source ID: "+key));
    return used.insert(key).second ? key : editing::freshId(used,key);
}

template<class T> void remapKeys(std::map<string,T> &values,const IdMap &ids) {
    std::map<string,T> mapped;
    for (auto &[key,value] : values)
        if (auto it=ids.find(key);it!=ids.end()) mapped.emplace(it->second,std::move(value));
    values.swap(mapped);
}
} // namespace

EditPlan Project::planLoadUnits(const vector<string> &names) const {
    EditPlan plan(identity_,revision_);
    if (names.empty()) return plan;
    auto reject = [&](Diagnostic status) {
        plan.operations_.clear();
        plan.loaded_.clear();
        plan.changes_.clear();
        plan.blockers_.push_back(std::move(status));
        return std::move(plan);
    };
    std::set<string> modules, slots;
    auto ids = editing::occupiedIds(document());
    auto env = design_.environment;
    for (const auto &[key,info] : env.sources) {
        ids.insert(key);
        for (const auto &[id,_] : info.declarations) ids.insert(id);
        for (const auto &[id,_] : info.code) ids.insert(id);
    }
    for (const auto &[key,_] : env.simulation_headers) ids.insert(key);
    for (const auto &unit : document().units)
        if (unit.kind=="module" || unit.kind=="component_interface") modules.insert(unit.name);
    for (const auto &i : document().imports) slots.insert(i.slot);
    for (const auto &[key,_] : env.assets) slots.insert(key);
    for (const auto &[key,_] : env.discover) slots.insert(key);
    for (const auto &name : names) {
        if (!validName(name)) return reject(failure(ErrorCode::IR_SCHEMA,"Invalid module name: "+name));
        if (!modules.insert(name).second) return reject(failure(ErrorCode::IR_BIND,"Module already loaded: "+name));
    }
    try {
        auto factory = provider_;
        auto lookup = factory ? factory() : UnitLookup{};
        if (!lookup) return reject(failure(ErrorCode::IR_PROVIDER,"No module lookup"));
        for (const auto &name : names) {
            auto view = lookup(name);
            if (!view) return reject(failure(ErrorCode::IR_NOT_FOUND,"Missing module: "+name));
            auto bundle = UnitBundle::own(projectSourceKey(name),*view);
            auto &source = bundle.design;
            if (std::ranges::count(source.document.units,view->unit.id,&Unit::id)!=1)
                return reject(failure(ErrorCode::IR_ID,"Ambiguous source unit: "+name));
            auto unit = bundle.view().unit;
            if (unit.kind!="module" || unit.name!=name)
                return reject(failure(ErrorCode::IR_IMPORT,"Expected module: "+name));
            detail::validateSourceFormat(unit,bundle.provider);
            LoadedUnitMap mapping{bundle.provider,name};
            mapping.hostSourceKey = view->sourceKey;
            const auto old = unit.id;
            unit.id = mapping.ids[old] = reserve(ids,old);
            auto visit = [&](auto &&self,Node &n) -> void {
                const auto key=n.id;
                n.id = mapping.ids[key] = reserve(ids,key);
                if (n.kind=="rom") {
                    auto &slot = n.attrs.at("init");
                    if (!mapping.slots.contains(slot)) {
                        const auto &imports = source.document.imports;
                        const auto &assets = source.environment.assets;
                        if (std::ranges::count(imports,slot,&Import::slot)!=1 ||
                            std::ranges::find(imports,slot,&Import::slot)->kind!="asset" ||
                            !assets.contains(slot) || assets.at(slot).empty()) {
                            auto error=failure(ErrorCode::IR_IMPORT,"Unresolved ROM slot: "+slot,"/init",old,key);
                            error.sourceKey=bundle.provider;
                            raiseDiagnostic(std::move(error));
                        }
                        auto next=reserve(slots,slot);
                        mapping.slots.emplace(slot,next);
                        env.assets[next]=assets.at(slot);
                        if (source.environment.discover.contains(slot))
                            env.discover[next]=source.environment.discover.at(slot);
                        plan.operations_.push_back(std::make_shared<AddImport>(Import{"asset",next}));
                    }
                    slot=mapping.slots.at(slot);
                }
                for (auto list : {&n.decls,&n.endpoints,&n.states})
                    for (auto &child : *list) self(self,child);
            };
            for (auto &n : unit.decls) visit(visit,n);
            if (auto it=source.environment.sources.find(old);it!=source.environment.sources.end()) {
                auto info = it->second;
                remapKeys(info.declarations,mapping.ids);
                remapKeys(info.code,mapping.ids);
                env.sources.emplace(unit.id,std::move(info));
            }
            if (auto it=source.environment.simulation_headers.find(old);it!=source.environment.simulation_headers.end())
                env.simulation_headers.emplace(unit.id,it->second);
            remapKeys(source.document.origins,mapping.ids);
            auto add=std::make_shared<AddUnit>(std::move(unit));
            add->origins = std::move(source.document.origins);
            plan.changes_.push_back({add->unit.id,"unit",{},name});
            plan.operations_.push_back(std::move(add));
            plan.loaded_.push_back(std::move(mapping));
        }
        plan.operations_.push_back(std::make_shared<SetEnvironment>(std::move(env)));
    } catch (const std::exception &e) {
        return reject(diagnose(document(),e,ErrorCode::IR_PROVIDER));
    } catch (...) {
        return reject(failure(ErrorCode::IR_PROVIDER,"Lookup failed"));
    }
    return plan;
}
} // namespace vulir
