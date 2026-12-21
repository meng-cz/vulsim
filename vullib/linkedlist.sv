`timescale 1ns/1ps

module VulLinkedList #(
    parameter int Depth = 1, Width = 1,
    parameter int HeadReads = 1, TailReads = 1, HeadWrites = 1, TailWrites = 1,
    parameter bit HeadWriteFirst = 0, TailWriteFirst = 0, TailFirst = 0,
    localparam int Reads = HeadReads + TailReads, Writes = HeadWrites + TailWrites
) (
    input logic clk, rstn,
    input logic ren [Reads], pop [Reads],
    output logic rvalid [Reads],
    output logic [Width-1:0] rdata [Reads],
    input logic wen [Writes],
    input logic [Width-1:0] wdata [Writes],
    output logic accepted [Writes],
    input logic clear_all [1],
    output wire [31:0] count [1]
);
    localparam int IW = Depth > 1 ? $clog2(Depth) : 1;
    localparam int CW = $clog2(Depth + 1);
    typedef logic [IW-1:0] index_t;
    typedef struct packed {
        index_t prev, nxt;
        logic [Width-1:0] data;
    } node_t;

    node_t nodes [Depth], nodes_d [Depth];
    index_t head, tail, free_head, head_d, tail_d, free_d;
    logic [CW-1:0] used, used_d;
    logic valid_d [Reads], accepted_d [Writes];
    logic [Width-1:0] data_d [Reads];
    assign count[0] = 32'(used);

    // Each port sees the updates of earlier ports. A free node uses nxt as
    // its free-list link. Only links between occupied neighbours are followed.
    always_comb begin
        nodes_d = nodes;
        head_d = head;
        tail_d = tail;
        free_d = free_head;
        used_d = used;
        for (int p = 0; p < Reads; ++p) begin
            valid_d[p] = 0;
            data_d[p] = '0;
        end
        // Read-first ends, all insertions, then write-first ends.
        for (int phase = 0; phase < 3; ++phase) begin
            if (phase == 1) begin
                for (int i = 0; i < Writes; ++i) begin
                    int p;
                    index_t slot;
                    p = TailFirst ? (i + HeadWrites) % Writes : i;
                    slot = free_d;
                    accepted_d[p] = wen[p] && used_d < CW'(Depth);
                    if (accepted_d[p]) begin
                        free_d = nodes_d[slot].nxt;
                        nodes_d[slot].data = wdata[p];
                        if (used_d == 0) begin
                            head_d = slot;
                            tail_d = slot;
                        end else if (p >= HeadWrites) begin
                            nodes_d[tail_d].nxt = slot;
                            nodes_d[slot].prev = tail_d;
                            tail_d = slot;
                        end else begin
                            nodes_d[head_d].prev = slot;
                            nodes_d[slot].nxt = head_d;
                            head_d = slot;
                        end
                        used_d = used_d + 1'b1;
                    end
                end
            end else begin
                for (int i = 0; i < Reads; ++i) begin
                    int p;
                    logic back;
                    index_t slot;
                    p = TailFirst ? (i + HeadReads) % Reads : i;
                    back = p >= HeadReads;
                    slot = back ? tail_d : head_d;
                    if ((back ? TailWriteFirst : HeadWriteFirst) == (phase == 2) && ren[p] && used_d != 0) begin
                        valid_d[p] = 1;
                        data_d[p] = nodes_d[slot].data;
                        if (pop[p]) begin
                            if (used_d == 1) begin
                                head_d = '0;
                                tail_d = '0;
                            end else if (back) tail_d = nodes_d[slot].prev;
                            else head_d = nodes_d[slot].nxt;
                            used_d = used_d - 1'b1;
                            nodes_d[slot].nxt = free_d;
                            free_d = slot;
                        end
                    end
                end
            end
        end
        if (!rstn || clear_all[0]) begin
            head_d = '0;
            tail_d = '0;
            free_d = '0;
            used_d = '0;
            for (int i = 0; i < Depth; ++i) nodes_d[i].nxt = IW'(i + 1);
            for (int p = 0; p < Reads; ++p) begin
                valid_d[p] = 0;
                data_d[p] = '0;
            end
            for (int p = 0; p < Writes; ++p) accepted_d[p] = 0;
        end
    end

    always_ff @(posedge clk) begin
        nodes <= nodes_d;
        head <= head_d;
        tail <= tail_d;
        free_head <= free_d;
        used <= used_d;
        rvalid <= valid_d;
        rdata <= data_d;
        accepted <= accepted_d;
    end
endmodule
