`timescale 1ns/1ps

module VulPriorityQueue #(
    parameter int Depth = 1, KW = 1, VW = 1, PriorityBits = KW,
    parameter int ReadPorts = 1, WritePorts = 1,
    parameter bit StoreKey = 0, HasValue = 0, MinFirst = 0, WriteFirst = 0
) (
    input logic clk, rstn,
    input logic ren [ReadPorts], pop [ReadPorts],
    output logic rvalid [ReadPorts],
    output logic [KW-1:0] rkey [ReadPorts],
    output logic [VW-1:0] rdata [ReadPorts],
    input logic wen [WritePorts],
    input logic [KW-1:0] wkey [WritePorts],
    input logic [VW-1:0] wdata [WritePorts],
    input logic [PriorityBits-1:0] wprio [WritePorts],
    output logic accepted [WritePorts],
    input logic clear_all [1],
    output wire [31:0] count [1]
);
    localparam int CW = $clog2(Depth + 1);
    localparam int IW = Depth > 1 ? $clog2(Depth) : 1;
    // An unmodified integer key is already present in the rank.
    localparam int KeyBits = StoreKey ? KW : 0;
    localparam int PayloadBits = KeyBits + (HasValue ? VW : 0);
    localparam bit Indirect = Depth > 1 && PayloadBits > IW;
    localparam int DW = PayloadBits > 0 ? PayloadBits : 1;
    localparam int RW = Indirect ? IW : DW;
    typedef struct packed {
        logic [PriorityBits-1:0] rank;
        logic [RW-1:0] token;
    } entry_t;
    // In indirect mode tokens are a permutation of the slots. The suffix
    // starting at used contains free slots, so no allocation scan is needed.
    entry_t items [Depth], items_d [Depth];
    logic [DW-1:0] payload [Depth], payload_d [Depth];
    logic [CW-1:0] used, used_d;
    logic valid_d [ReadPorts], accepted_d [WritePorts];
    logic [KW-1:0] key_d [ReadPorts];
    logic [VW-1:0] data_d [ReadPorts];
    assign count[0] = 32'(used);

    always_comb begin
        items_d = items;
        payload_d = payload;
        used_d = used;
        for (int phase = 0; phase < 2; ++phase) begin
            if (WriteFirst == (phase == 0)) begin
                for (int p = 0; p < WritePorts; ++p) begin
                    int pos;
                    logic [DW-1:0] data;
                    logic [RW-1:0] token;
                    pos = int'(used_d);
                    data = (StoreKey ? DW'(wkey[p]) : '0) |
                           (HasValue ? DW'(wdata[p]) << KeyBits : '0);
                    token = RW'(data);
                    accepted_d[p] = wen[p] && used_d < CW'(Depth);
                    if (accepted_d[p]) begin
                        if (Indirect) begin
                            token = items_d[pos].token;
                            payload_d[IW'(token)] = data;
                        end
                        // Move only the occupied suffix. Keep older equal ranks first.
                        for (int i = Depth - 1; i >= 0; --i)
                            if (i < int'(used_d) && (MinFirst ? wprio[p] < items_d[i].rank :
                                                                  wprio[p] > items_d[i].rank))
                                pos = i;
                        for (int i = Depth - 1; i > 0; --i)
                            if (i > pos && i <= int'(used_d)) items_d[i] = items_d[i - 1];
                        items_d[pos] = {wprio[p], token};
                        used_d = used_d + 1'b1;
                    end
                end
            end else begin
                for (int p = 0; p < ReadPorts; ++p) begin
                    entry_t front;
                    logic [DW-1:0] data;
                    front = items_d[0];
                    data = Indirect ? payload_d[IW'(front.token)] : DW'(front.token);
                    valid_d[p] = ren[p] && used_d != 0;
                    key_d[p] = valid_d[p] ? (StoreKey ? KW'(data) : KW'(front.rank)) : '0;
                    data_d[p] = valid_d[p] && HasValue ? VW'(data >> KeyBits) : '0;
                    if (valid_d[p] && pop[p]) begin
                        for (int i = 1; i < Depth; ++i)
                            if (i < int'(used_d)) items_d[i - 1] = items_d[i];
                        used_d = used_d - 1'b1;
                        // The next insertion can reuse this slot immediately.
                        if (Indirect) items_d[int'(used_d)].token = front.token;
                    end
                end
            end
        end
        if (!rstn || clear_all[0]) begin
            used_d = '0;
            if (Indirect)
                for (int i = 0; i < Depth; ++i) items_d[i].token = RW'(i);
            for (int p = 0; p < ReadPorts; ++p) begin
                valid_d[p] = 0;
                key_d[p] = '0;
                data_d[p] = '0;
            end
            for (int p = 0; p < WritePorts; ++p) accepted_d[p] = 0;
        end
    end

    if (Indirect) begin : payload_store
        always_ff @(posedge clk) payload <= payload_d;
    end else begin : inline_store
        assign payload = '{default:'0};
    end
    if (PayloadBits == 0) begin : rank_only
        // No token registers for an integer queue with an identity key.
        for (genvar i = 0; i < Depth; ++i) begin : slots
            logic [PriorityBits-1:0] rank;
            always_ff @(posedge clk) rank <= items_d[i].rank;
            assign items[i] = {rank, 1'b0};
        end
    end else begin : ranked_items
        always_ff @(posedge clk) items <= items_d;
    end
    always_ff @(posedge clk) begin
        used <= used_d;
        rvalid <= valid_d;
        rkey <= key_d;
        rdata <= data_d;
        accepted <= accepted_d;
    end
endmodule
