#include "detail.hpp"

namespace rtlgen::detail {

void _procLinkedLists(RTLGenContext &ctx) {
    for (const auto &list : ctx.module.linked_lists) {
        EmissionScope origin(ctx, ctx.declaration(list.name));
        const string prefix = list.name + "__list_";
        string inst = "VulLinkedList #(\n  .Depth(" + std::to_string(list.depth) +
            "), .Width(" + std::to_string(list.width) +
            "),\n  .HeadReads(" + std::to_string(list.head_reads) +
            "), .TailReads(" + std::to_string(list.tail_reads) +
            "), .HeadWrites(" + std::to_string(list.head_writes) +
            "), .TailWrites(" + std::to_string(list.tail_writes) +
            "),\n  .HeadWriteFirst(" + std::to_string(list.head_write_first) +
            "), .TailWriteFirst(" + std::to_string(list.tail_write_first) +
            "), .TailFirst(" + std::to_string(list.tail_first) +
            ")\n) " + list.name + "__inst (\n  .clk(clk), .rstn(rstn)";
        const auto reads = list.head_reads + list.tail_reads;
        const auto writes = list.head_writes + list.tail_writes;
        addArrayPort(ctx, inst, prefix, reads, "ren", 0);
        addArrayPort(ctx, inst, prefix, reads, "pop", 0);
        addArrayPort(ctx, inst, prefix, reads, "rvalid", 0, true);
        addArrayPort(ctx, inst, prefix, reads, "rdata", list.width, true);
        addArrayPort(ctx, inst, prefix, writes, "wen", 0);
        addArrayPort(ctx, inst, prefix, writes, "wdata", list.width);
        addArrayPort(ctx, inst, prefix, writes, "accepted", 0, true);
        addArrayPort(ctx, inst, prefix, 1, "clear_all", 0);
        addArrayPort(ctx, inst, prefix, 1, "count", 32, true);
        ctx.rtl_inst.push_back(inst + "\n);\n");
    }
}

} // namespace rtlgen::detail
