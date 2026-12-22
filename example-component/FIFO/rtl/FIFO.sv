`timescale 1ns/1ps
module VulFifo #(
    parameter int WIDTH = 32,
    parameter int DEPTH = 16,
    parameter int BYPASS = 0,
    localparam int COUNT_BITS = $clog2(DEPTH + 1),
    localparam int PTR_BITS = DEPTH == 1 ? 1 : $clog2(DEPTH)
) (
    input logic clk, rstn,
    input logic flush__vld__,
    input logic enq__vld__,
    input logic [WIDTH-1:0] enq_data__,
    output logic enq__rdy__,
    input logic deq__vld__,
    output logic deq__rdy__,
    output logic [WIDTH-1:0] deq_data__,
    input logic cycle__vld__, cycle_in_valid__, cycle_out_valid__,
    input logic [WIDTH-1:0] cycle_data__,
    output logic cycle_in_ready__, cycle_out_ready__,
    output logic [WIDTH-1:0] cycle_item__,
    output logic [COUNT_BITS-1:0] count__query__
);
    logic [PTR_BITS-1:0] head, tail;
    logic [WIDTH-1:0] words [DEPTH];
    wire empty = count__query__ == 0;
    wire full = count__query__ == COUNT_BITS'(DEPTH);
    wire [WIDTH-1:0] incoming = cycle__vld__ ? cycle_data__ : enq_data__;

    assign cycle_out_ready__ = !flush__vld__ && (!empty || (BYPASS != 0 && cycle_in_valid__));
    assign cycle_in_ready__ = !flush__vld__ && (!full || cycle_out_valid__);
    assign enq__rdy__ = !cycle__vld__ && !flush__vld__ && !full;
    assign deq__rdy__ = !cycle__vld__ && !flush__vld__ && (!empty || (BYPASS != 0 && enq__vld__));
    assign cycle_item__ = empty ? incoming : words[head];
    assign deq_data__ = cycle_item__;
    wire push = cycle__vld__ ? cycle_in_valid__ && cycle_in_ready__ : enq__vld__ && enq__rdy__;
    wire pop = cycle__vld__ ? cycle_out_valid__ && cycle_out_ready__ : deq__vld__ && deq__rdy__;

    always_ff @(posedge clk) begin
        if (!rstn || flush__vld__) begin
            head <= '0;
            tail <= '0;
            count__query__ <= '0;
        end else if (!(empty && push && pop)) begin
            if (push) begin
                words[tail] <= incoming;
                tail <= tail == PTR_BITS'(DEPTH-1) ? '0 : tail + 1'b1;
            end
            if (pop) head <= head == PTR_BITS'(DEPTH-1) ? '0 : head + 1'b1;
            if (push != pop)
                count__query__ <= push ? count__query__ + 1'b1 : count__query__ - 1'b1;
        end
    end
endmodule
