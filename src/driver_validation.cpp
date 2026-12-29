#include "vulir/emit_options.hpp"
#include "emission_project.hpp"
#include "module/instance.hpp"

namespace vulir {
void validateRtlDriver(const VulConcreteProject &project, const EmitOptions &options) {
    if (!project.top_module_instance)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "RTL generation requires a top module", "/entry/top"));
    if (options.test_driver && !project.sim_top)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "Verilator driver requires a test harness", "/entry/harness"));
    if (options.journal && !options.test_driver)
        throw VulException("E_ARG: Journaling requires a TestMain driver");
    if (!options.processes) throw VulException("E_ARG: RTL process count must be positive");
    if (options.release && options.test_driver) {
        for (const auto &[name, query] : project.test_harness.queries) {
            auto port = project.top_module_instance->queries.find(name);
            if (port != project.top_module_instance->queries.end() && port->second.debug)
                throw VulException("E_INTERFACE: release RTL omits debug query " + name + " used by TestMain");
        }
    }
}
} // namespace vulir
