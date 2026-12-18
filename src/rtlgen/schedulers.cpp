#include "detail.hpp"

namespace rtlgen::detail {

void _procSchedulers(RTLGenContext &ctx) {
    for (const auto &q : ctx.module.priority_queues) {
        EmissionScope origin(ctx, ctx.declaration(q.name));
        const string p = q.name + "__pq_";
        string inst = "VulPriorityQueue #(\n  .Depth(" + std::to_string(q.depth) +
            "), .KW(" + std::to_string(q.key_width) + "), .VW(" + std::to_string(q.value_width) +
            "), .PriorityBits(" + std::to_string(q.priority_bits) +
            "), .StoreKey(" + std::to_string(q.storeKey()) + "), .HasValue(" + std::to_string(q.has_value) +
            "),\n  .ReadPorts(" + std::to_string(q.read_ports) + "), .WritePorts(" + std::to_string(q.write_ports) +
            "), .MinFirst(" + std::to_string(q.min_first) + "), .WriteFirst(" + std::to_string(q.write_first) +
            ")\n) " + q.name + "__inst (\n  .clk(clk), .rstn(rstn)";
        addArrayPort(ctx, inst, p, q.read_ports, "ren", 0);
        addArrayPort(ctx, inst, p, q.read_ports, "pop", 0);
        addArrayPort(ctx, inst, p, q.read_ports, "rvalid", 0, true);
        addArrayPort(ctx, inst, p, q.read_ports, "rkey", q.key_width, true);
        if (q.has_value) addArrayPort(ctx, inst, p, q.read_ports, "rdata", q.value_width, true);
        else inst += ",\n  .rdata()";
        addArrayPort(ctx, inst, p, q.write_ports, "wen", 0);
        if (q.storeKey()) addArrayPort(ctx, inst, p, q.write_ports, "wkey", q.key_width);
        else inst += ",\n  .wkey('{default:'0})";
        if (q.has_value) addArrayPort(ctx, inst, p, q.write_ports, "wdata", q.value_width);
        else inst += ",\n  .wdata('{default:'0})";
        addArrayPort(ctx, inst, p, q.write_ports, "wprio", q.priority_bits);
        addArrayPort(ctx, inst, p, q.write_ports, "accepted", 0, true);
        addArrayPort(ctx, inst, p, 1, "clear_all", 0);
        addArrayPort(ctx, inst, p, 1, "count", 32, true);
        ctx.rtl_inst.push_back(inst + "\n);\n");
    }
    for (const auto &pool : ctx.module.id_pools) {
        EmissionScope origin(ctx, ctx.declaration(pool.name));
        const string p = pool.name + "__pool_";
        string inst = "VulIDPool #(\n  .Size(" + std::to_string(pool.size) +
            "), .AllocPorts(" + std::to_string(pool.alloc_ports) + "), .FreePorts(" + std::to_string(pool.free_ports) +
            "),\n  .RoundRobin(" + std::to_string(pool.round_robin) + "), .FreeFirst(" + std::to_string(pool.free_first) +
            ")\n) " + pool.name + "__inst (\n  .clk(clk), .rstn(rstn)";
        addArrayPort(ctx, inst, p, pool.alloc_ports, "request", 0);
        addArrayPort(ctx, inst, p, pool.alloc_ports, "granted", 0, true);
        addArrayPort(ctx, inst, p, pool.alloc_ports, "result", 32, true);
        addArrayPort(ctx, inst, p, pool.free_ports, "release_en", 0);
        addArrayPort(ctx, inst, p, pool.free_ports, "release_id", 32);
        addArrayPort(ctx, inst, p, pool.free_ports, "freed", 0, true);
        addArrayPort(ctx, inst, p, 1, "clear_all", 0);
        addArrayPort(ctx, inst, p, 1, "count", 32, true);
        ctx.rtl_inst.push_back(inst + "\n);\n");
    }
}

} // namespace rtlgen::detail
