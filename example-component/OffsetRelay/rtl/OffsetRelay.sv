`timescale 1ns/1ps

module OffsetRelay #(
    parameter logic [31:0] OFFSET = 1,
    parameter logic [31:0] LANE = 0
) (
    input logic clk,
    input logic rstn,
    input logic push__vld__,
    output logic push__rdy__,
    input logic [31:0] push_word__,
    output logic relay__vld__,
    output logic [31:0] relay_data__,
    output logic [31:0] snapshot__query__
);

    `include "rtl/offset_relay_math.svh"

    assign push__rdy__ = push_word__ != 0;
    assign relay__vld__ = push__vld__ && push__rdy__;
    assign relay_data__ = add_offset(push_word__, OFFSET, LANE);

    always_ff @(posedge clk) begin
        if (!rstn)
            snapshot__query__ <= '0;
        else if (relay__vld__)
            snapshot__query__ <= relay_data__;
    end
endmodule
