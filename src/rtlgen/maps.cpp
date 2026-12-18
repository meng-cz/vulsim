#include "detail.hpp"

namespace rtlgen::detail {

void _procMaps(RTLGenContext &ctx) {
    for (const auto &m : ctx.module.maps) {
        EmissionScope origin(ctx, ctx.declaration(m.name));
        const string prefix = m.name + "__map_";
        const string reads = std::to_string(m.read_ports);
        const string writes = std::to_string(m.write_ports);
        string inst = "VulMap #(\n  .Sets(" + std::to_string(m.sets) + "), .Ways(" +
            std::to_string(m.ways) + "), .Policy(" + std::to_string(m.policy) +
            "),\n  .ReadPorts(" + reads + "), .WritePorts(" + writes +
            "),\n  .Sync(" + std::to_string(m.sync) + "), .WriteFirst(" + std::to_string(m.write_first) +
            "), .KW(" + std::to_string(m.key_width) + "), .VW(" + std::to_string(m.value_width) +
            "), .HasValue(" + std::to_string(m.has_value) +
            "), .UseTag(" + std::to_string(m.custom_hash && m.hash_width < m.key_width) +
            "), .HW(" + std::to_string(m.hash_width) + ")\n) " + m.name + "__inst (\n  .clk(clk), .rstn(rstn)";
        auto port = [&](unsigned count, const string &name, unsigned width, bool input = false) {
            addArrayPort(ctx, inst, prefix, count, name, width, input);
        };
        port(m.read_ports, "ren", 0);
        port(m.read_ports, "rkey", m.key_width);
        port(m.read_ports, "rhash", m.hash_width);
        port(m.read_ports, "hit", 0, true);
        if (m.has_value) port(m.read_ports, "rdata", m.value_width, true);
        else inst += ",\n  .rdata()";
        port(m.write_ports, "wen", 0);
        port(m.write_ports, "erase", 0);
        port(m.write_ports, "clear_all", 0);
        port(m.write_ports, "wkey", m.key_width);
        port(m.write_ports, "whash", m.hash_width);
        if (m.has_value) port(m.write_ports, "wdata", m.value_width);
        else inst += ",\n  .wdata('{default:'0})";
        ctx.rtl_inst.push_back(inst + "\n);\n");
    }
}

} // namespace rtlgen::detail
