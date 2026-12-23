#pragma once

#include "transactions.hpp"
#include "schedule.hpp"
#include <set>

// Before elaboration type is the user's type expression. After binding signature
// is shared by the semantic pass and the physical registers.
struct VulStageField {
    string name, type;
    VulDebugLoc declaration_loc;
    vector<string> reset_codelines;
    VulDebugLocs reset_codelines_debug;
    VulStaticTypeSignature signature{};
};

struct VulStage {
    string name;
    VulDebugLoc declaration_loc;
    vector<VulStageField> states, outputs; // outgoing boundary only (empty at SL)
    vector<string> codelines;
    VulDebugLocs codelines_debug;
    std::set<string> blocked_requests; // Concrete slots reachable with isstalled() true.
};

struct VulStagedPipeline {
    string name;
    VulDebugLoc declaration_loc;
    vector<VulStageField> iregs, oregs;
    string ovalid;
    vector<VulStage> stages;
};

struct VulStaticModuleInstance;
namespace vulmodule::detail {
struct StagedContext {
    VulStaticModuleInstance &instance;
    const VulStaticConfigLib &local_config_lib;
    VulStaticBundleLib local_config_library;
    const vector<string> &global_helpers;
    unordered_map<string, VulStaticReqServ> ports;
    string library;
};
inline string stagedPrefix(const VulStagedPipeline &pipe) {
    return "__vul_sp_" + std::to_string(pipe.name.size()) + "_" + pipe.name + "_";
}
void lowerStagedInterfaces(StagedContext &ctx);
std::set<ServiceEndpoint> analyzeStagedPipeline(const StagedContext &ctx, VulStagedPipeline &pipe);
void lowerStagedPipelines(VulStaticModuleInstance &instance, const VulStaticBundleLib &globals,
                          const vector<string> &helpers, const string &library);
}
