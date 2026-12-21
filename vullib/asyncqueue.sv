`timescale 1ns/1ps

// Related clocks only. Enable is transparent while the parent clock is low,
// then stable throughout its high phase. Reset opens every gate.
module VulClockDivider #(parameter int unsigned Ratio = 2, Phase = 0) (
    input wire clk, input wire rstn, output wire child_clk, output logic active
);
    localparam int Bits = $clog2(Ratio);
    logic [Bits-1:0] phase;
    always @(posedge clk)
        if (!rstn) phase <= Bits'(Phase == 0 ? 0 : Ratio - Phase);
        else if (active) phase <= '0;
        else phase <= phase + 1'b1;
    always_latch if (!clk) active = !rstn || phase == Bits'(Ratio-1);
    assign child_clk = clk & active;
endmodule

// Both related-domain requests are strobed at the common source edge.
// The count at the start of the cycle determines the two independent grants.
module VulAsyncQueue #(
    parameter int unsigned Width = 8, Depth = 4, E = 1, D = 1,
    parameter bit Check = 1
) (
    input wire clk, input wire rstn,
    output wire [7:0] ready, input wire push,
    input wire [E-1:0] mask, input wire [Width*E-1:0] in_data,
    output wire [7:0] valid, input wire pop, output logic [Width*D-1:0] out_data
);
    localparam int AB = Depth <= 1 ? 1 : $clog2(Depth);
    localparam int CB = $clog2(Depth+1);
    logic [Width-1:0] mem[0:Depth-1];
    logic [AB-1:0] head, tail;
    logic [CB-1:0] used;
    wire [31:0] occupied = 32'(used);
    wire [31:0] space_left = Depth - occupied;
    assign ready = 8'(space_left < E ? space_left : E);
    assign valid = 8'(occupied < D ? occupied : D);
    wire [31:0] removed = pop ? 32'(valid) : 0;
    wire [31:0] added = push ? $countones(mask) : 0;

    function automatic [AB-1:0] offset(input logic [AB-1:0] pos, input int unsigned delta);
        logic [31:0] sum;
        sum = 32'(pos) + delta;
        offset = AB'(sum >= Depth ? sum - Depth : sum);
    endfunction

    always_comb begin
        out_data = '0;
        for (int i = 0; i < D; ++i)
            if (i < occupied) out_data[i*Width +: Width] = mem[offset(head,i)];
    end

    always @(posedge clk) begin
        if (!rstn) begin
            head <= '0;
            tail <= '0;
            used <= '0;
        end else begin
            head <= offset(head,removed);
            tail <= offset(tail,added);
            used <= CB'(occupied + added - removed);
        end
    end
    if (Check) begin : check_transfers
        always @(posedge clk)
            if (rstn && ((pop && valid == 0) || added > 32'(ready)))
                $fatal(1, "ASYNCQUEUE invalid transfer");
    end
    for (genvar i = 0; i < E; ++i) begin : writers
        wire [31:0] rank;
        if (i == 0) assign rank = 0;
        else assign rank = $countones(mask[i-1:0]);
        always @(posedge clk)
            if (rstn && push && mask[i])
                mem[offset(tail,rank)] <= in_data[i*Width +: Width];
    end
endmodule

// Dual-clock FIFO. Each slot has a request toggle and an acknowledgement.
// A slot is held stable until its acknowledgement has crossed back. The
// prefix scans stop at a hole even if individual synchronizers resolve in a
// different order. No binary pointer or multi-lane count crosses a domain.
module VulCdcQueue #(
    parameter int unsigned Width = 8, Depth = 4, E = 1, D = 1,
    parameter bit Check = 1
) (
    input wire wclk, rclk, rstn,
    output logic [7:0] ready, input wire push,
    input wire [E-1:0] mask, input wire [Width*E-1:0] in_data,
    output logic [7:0] valid, input wire pop, output logic [Width*D-1:0] out_data
);
    localparam int AB = Depth <= 1 ? 1 : $clog2(Depth);
    logic [Width-1:0] mem[0:Depth-1];
    logic [AB-1:0] head, tail;
    logic [Depth-1:0] written, taken;
    (* ASYNC_REG = "TRUE" *) logic [Depth-1:0] ack_meta, ack_sync;
    (* ASYNC_REG = "TRUE" *) logic [Depth-1:0] req_meta, req_sync;
    wire [31:0] added = push ? $countones(mask) : 0;
    function automatic [AB-1:0] offset(input logic [AB-1:0] pos, input int unsigned delta);
        logic [31:0] sum;
        sum = 32'(pos) + delta;
        offset = AB'(sum >= Depth ? sum - Depth : sum);
    endfunction

    always_comb begin
        ready = 0;
        for (int i = 0; i < E && i < Depth; ++i)
            if (32'(ready) == i && written[offset(tail,i)] == ack_sync[offset(tail,i)])
                ready = ready + 1'b1;
    end
    always_comb begin
        valid = 0;
        out_data = '0;
        for (int i = 0; i < D && i < Depth; ++i)
            if (32'(valid) == i && req_sync[offset(head,i)] != taken[offset(head,i)]) begin
                out_data[i*Width +: Width] = mem[offset(head,i)];
                valid = valid + 1'b1;
            end
    end

    always @(posedge wclk) begin
        if (!rstn) begin
            tail <= '0;
            written <= '0;
            ack_meta <= '0;
            ack_sync <= '0;
        end else begin
            ack_meta <= taken;
            ack_sync <= ack_meta;
            tail <= offset(tail,added);
            for (int i = 0; i < E && i < Depth; ++i)
                if (i < added) written[offset(tail,i)] <= ~written[offset(tail,i)];
        end
    end
    for (genvar i = 0; i < E; ++i) begin : writers
        wire [31:0] rank;
        if (i == 0) assign rank = 0;
        else assign rank = $countones(mask[i-1:0]);
        always @(posedge wclk)
            if (rstn && push && mask[i])
                mem[offset(tail,rank)] <= in_data[i*Width +: Width];
    end

    always @(posedge rclk) begin
        if (!rstn) begin
            head <= '0;
            taken <= '0;
            req_meta <= '0;
            req_sync <= '0;
        end else begin
            req_meta <= written;
            req_sync <= req_meta;
            if (pop) begin
                head <= offset(head,32'(valid));
                for (int i = 0; i < D && i < Depth; ++i)
                    if (i < 32'(valid)) taken[offset(head,i)] <= req_sync[offset(head,i)];
            end
        end
    end
    if (Check) begin : check_transfers
        always @(posedge wclk)
            if (rstn && added > 32'(ready)) $fatal(1, "ASYNCQUEUE invalid write");
        always @(posedge rclk)
            if (rstn && pop && valid == 0) $fatal(1, "ASYNCQUEUE invalid read");
    end
endmodule
