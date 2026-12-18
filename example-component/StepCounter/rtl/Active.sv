`timescale 1ns/1ps

module StepCounterActive #(
    parameter int STEP = 1,
    parameter int DELTA = STEP * 2
) (
    input logic clk,
    input logic rstn,
    output logic [31:0] count__query__
);
    `include "rtl/step.svh"

    always_ff @(posedge clk) begin
        if (!rstn)
            count__query__ <= '0;
        else
            count__query__ <= advance(count__query__);
    end
endmodule
