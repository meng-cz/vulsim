`timescale 1ns/1ps
// VUL binds all parameters at instantiation. Defaults only support standalone lint.
// PARAMETER(LANES, 1 + 1);
// REQUEST(fetch, handshake=true, dims=[LANES, 2], ARG(uint32_t) addr, RESP(uint32_t) value, ARG(uint32_t) mask);
// SERVICE(send, handshake=true, priority=-3, dims=[LANES], ARG(uint32_t) data, RESP(uint32_t) result);
// QUERY(count, uint16_t);
// ASYNCENQ(push, type=Packet, width=LANES);
// ASYNCDEQ(pop, type=Packet, width=LANES);
module VulStub_Bridge #(
    parameter longint signed VUL_LANES = 1,
    parameter int LANES_fetch__vld__ = 1,
    parameter int LANES_fetch__rdy__ = 1,
    parameter int BITS_fetch_addr__ = 1,
    parameter int LANES_fetch_addr__ = 1,
    parameter int BITS_fetch_value__ = 1,
    parameter int LANES_fetch_value__ = 1,
    parameter int BITS_fetch_mask__ = 1,
    parameter int LANES_fetch_mask__ = 1,
    parameter int LANES_send__vld__ = 1,
    parameter int LANES_send__rdy__ = 1,
    parameter int BITS_send_data__ = 1,
    parameter int LANES_send_data__ = 1,
    parameter int BITS_send_result__ = 1,
    parameter int LANES_send_result__ = 1,
    parameter int BITS_count__query__ = 1,
    parameter int BITS___vul_async_port_push_count = 1,
    parameter int BITS___vul_async_port_push_data = 1,
    parameter int BITS___vul_async_port_push_mask = 1,
    parameter int BITS___vul_async_port_pop_count = 1,
    parameter int BITS___vul_async_port_pop_data = 1
) (
    input logic clk,
    input logic rstn,
    output logic fetch__vld__[LANES_fetch__vld__],
    input logic fetch__rdy__[LANES_fetch__rdy__],
    output logic [BITS_fetch_addr__-1:0] fetch_addr__[LANES_fetch_addr__],
    input logic [BITS_fetch_value__-1:0] fetch_value__[LANES_fetch_value__],
    output logic [BITS_fetch_mask__-1:0] fetch_mask__[LANES_fetch_mask__],
    input logic send__vld__[LANES_send__vld__],
    output logic send__rdy__[LANES_send__rdy__],
    input logic [BITS_send_data__-1:0] send_data__[LANES_send_data__],
    output logic [BITS_send_result__-1:0] send_result__[LANES_send_result__],
    output logic [BITS_count__query__-1:0] count__query__,
    input logic [BITS___vul_async_port_push_count-1:0] __vul_async_port_push_count,
    output logic __vul_async_port_push_fire,
    output logic [BITS___vul_async_port_push_data-1:0] __vul_async_port_push_data,
    output logic [BITS___vul_async_port_push_mask-1:0] __vul_async_port_push_mask,
    input logic [BITS___vul_async_port_pop_count-1:0] __vul_async_port_pop_count,
    output logic __vul_async_port_pop_fire,
    input logic [BITS___vul_async_port_pop_data-1:0] __vul_async_port_pop_data
);
    // TODO replace idle drivers with behavior, including reset and timing.
    // Update dependencies.calls and .combinational when adding REQUEST drivers.
    assign fetch__vld__ = '{default:'0};
    assign fetch_addr__ = '{default:'0};
    assign fetch_mask__ = '{default:'0};
    assign send__rdy__ = '{default:'0};
    assign send_result__ = '{default:'0};
    assign count__query__ = '0;
    assign __vul_async_port_push_fire = '0;
    assign __vul_async_port_push_data = '0;
    assign __vul_async_port_push_mask = '0;
    assign __vul_async_port_pop_fire = '0;
endmodule
