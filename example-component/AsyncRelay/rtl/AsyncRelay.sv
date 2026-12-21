`timescale 1ns/1ps

module AsyncRelay #(
    parameter logic [31:0] OFFSET = 1
) (
    input logic clk, rstn,
    input logic [7:0] __vul_async_port_rx_count,
    input logic [63:0] __vul_async_port_rx_data,
    output logic __vul_async_port_rx_fire,
    input logic [7:0] __vul_async_port_tx_count,
    output logic __vul_async_port_tx_fire,
    output logic [2:0] __vul_async_port_tx_mask,
    output logic [95:0] __vul_async_port_tx_data,
    output logic [31:0] processed__query__
);
    wire [7:0] n = __vul_async_port_rx_count;
    assign __vul_async_port_rx_fire = n != 0 && __vul_async_port_tx_count >= n;
    assign __vul_async_port_tx_fire = __vul_async_port_rx_fire;
    assign __vul_async_port_tx_mask = n == 2 ? 3'b101 : 3'b001;
    assign __vul_async_port_tx_data = {
        __vul_async_port_rx_data[63:32] + OFFSET,
        32'b0,
        __vul_async_port_rx_data[31:0] + OFFSET
    };

    always_ff @(posedge clk) begin
        if (!rstn) processed__query__ <= '0;
        else if (__vul_async_port_rx_fire) processed__query__ <= processed__query__ + 32'(n);
    end
endmodule
