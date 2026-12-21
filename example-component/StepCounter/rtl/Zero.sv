`timescale 1ns/1ps

module StepCounterZero #(
    parameter int STEP = 1,
    parameter int DELTA = STEP * 2
) (
    input logic clk,
    input logic rstn,
    output logic [31:0] count__query__
);
    assign count__query__ = '0;
endmodule
