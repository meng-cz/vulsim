#include "bridge.hpp"
#include "inputs.hpp"

namespace vulir::statics {
namespace fs = std::filesystem;

void assembleInputs(const StaticProject &model, const Blobs &blobs, VulEmissionProject &project,
                    const Nodes &nodes, const fs::path &work) {
    auto delivery = std::make_shared<EmissionInputs>();
    const auto &inputs = model.inputs();
    const auto files = model.files();
    auto path = [&](const Json &ref) {
        return files.row({staticIndex<'F'>(ref)}).path();
    };
    for (uint32_t i = 0; i < files.size(); ++i) {
        const auto file = files.row({i});
        VulResource res;
        res.output = file.path();
        res.digest = file.digest();
        res.executable = file.executable();
        res.bytes = blobs.at(res.digest);
        const auto &role = file.role();
        if (role == "runtime" || role == "timing") vulresource::write(res,work);
        else if (role == "lock") project.component_lock = std::move(res.bytes);
        else if (role == "rom") {
            auto resource = std::make_shared<VulResource>(std::move(res));
            project.resources.emplace(resource->output,resource);
        } else delivery->files.push_back(std::move(res));
    }
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto &assets = model.instances().at(StaticInstanceId{uint32_t(i)}).at("assets");
        for (auto &rom : nodes[i]->roms) {
            rom.init_path = path(assets.at(rom.slot));
            rom.resource = project.resources.at(rom.init_path);
        }
    }
    for (const auto &unit : inputs.at("units")) {
        auto &out = delivery->units.emplace_back();
        for (const auto &ref : unit.at("sources")) out.sources.push_back(path(ref));
        for (const auto &ref : unit.at("support")) out.support.push_back(path(ref));
        out.include_dirs = unit.at("includeDirs").get<vector<string>>();
    }
    if (auto driver = model.driver()) {
        // A system include may itself pull in private files. Older v1
        // packages only recorded directly included private roots.
        delivery->driver_files = inputs.contains("driverHeaders") && !inputs.at("driverHeaders").empty();
        for (const auto &header : driver->at("headers")) {
            delivery->driver_files |= header.contains("file");
            project.test_harness.includedHeaders.push_back(header.contains("file")
                ? path(header.at("file")) : header.at("name").get<string>());
        }
    }
    if (inputs.contains("trace")) delivery->observation = assembleTrace(inputs.at("trace"), nodes);
    project.emission_inputs = std::move(delivery);
}
} // namespace vulir::statics
