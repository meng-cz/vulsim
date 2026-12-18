`timescale 1ns/1ps

// Direct library instances. Shared stimuli exercise several arbitration rules
// on the same edge, without going through either VUL generator.
module Components (
    input logic clk, wclk, rclk, rstn, clear_all [1],
    output logic divided, active,

    input logic ren [2], pop [2], wen [2],
    input logic [7:0] data [2], keys [2],
    input logic [31:0] release_id [2],
    output logic granted [2], freed [2],
    output logic [31:0] ids [2], available [1],
    output logic list_valid [2], list_accepted [2],
    output logic [7:0] list_data [2],
    output logic [31:0] list_count [1],
    output logic pq_valid [2], pq_accepted [2],
    output logic [7:0] pq_keys [2], pq_data [2],
    output logic [31:0] pq_count [1],

    input logic [7:0] lookup_key [2],
    input logic erase [2], map_clear [2],
    output logic hit [2],
    output logic [7:0] values_out [2],

    input logic [2:0] read_addr [2], write_addr [2],
    output logic [7:0] ram_data [2], rom_data [2], single_data,

    input logic q_push, q_pop,
    output logic q_ready, q_valid,
    output logic [7:0] q_data,
    input logic [1:0] mp_push, mp_pop,
    input logic [7:0] lanes [3],
    output logic [1:0] mp_ready, mp_valid,
    output logic [7:0] mp_data [2],

    input logic [2:0] mask, cdc_mask,
    input logic take, cdc_take,
    output logic [7:0] ready, stream_valid, cdc_ready, cdc_valid,
    output logic [15:0] stream_data, cdc_data
);
    VulClockDivider #(.Ratio(3), .Phase(1)) divider (
        .clk, .rstn, .child_clk(divided), .active
    );

    VulIDPool #(.Size(7), .AllocPorts(2), .FreePorts(2), .RoundRobin(1)) pool (
        .clk, .rstn, .request(ren), .granted, .result(ids), .release_en(wen),
        .release_id, .freed, .clear_all, .count(available)
    );

    VulLinkedList #(.Depth(5), .Width(8), .HeadWriteFirst(1), .TailFirst(1)) list_dut (
        .clk, .rstn, .ren, .pop, .rvalid(list_valid), .rdata(list_data),
        .wen, .wdata(data), .accepted(list_accepted), .clear_all, .count(list_count)
    );

    logic [1:0] rank_in [2];
    logic [2:0] rhash [2], whash [2];
    for (genvar i = 0; i < 2; ++i) begin
        assign rank_in[i] = keys[i][1:0];
        assign rhash[i] = lookup_key[i][2:0];
        assign whash[i] = keys[i][2:0];
    end
    VulPriorityQueue #(.Depth(5), .KW(8), .VW(8), .PriorityBits(2), .StoreKey(1),
                       .HasValue(1), .MinFirst(1), .ReadPorts(2), .WritePorts(2)) pq (
        .clk, .rstn, .ren, .pop, .rvalid(pq_valid), .rkey(pq_keys), .rdata(pq_data),
        .wen, .wkey(keys), .wdata(data), .wprio(rank_in), .accepted(pq_accepted),
        .clear_all, .count(pq_count)
    );
    VulMap #(.Sets(3), .Ways(2), .KW(8), .VW(8), .HW(3), .UseTag(1),
             .ReadPorts(2), .WritePorts(2), .Policy(1), .Sync(1), .WriteFirst(1)) table_dut (
        .clk, .rstn, .ren, .rkey(lookup_key), .rhash, .hit, .rdata(values_out),
        .wen, .erase, .clear_all(map_clear), .wkey(keys), .whash, .wdata(data)
    );

    VulBRAM1RW #(.DataWidth(8), .AddrWidth(3)) single_port (
        .clk, .rstn, .s1_en(wen[0] || ren[0]), .s1_we(wen[0]), .s1_addr(write_addr[0]),
        .s1_wdata(data[0]), .s2_rdata(single_data)
    );
    VulBRAM #(.DataWidth(8), .AddrWidth(3), .WritePorts(2)) ram (
        .clk, .rstn, .s1_readreq(ren), .s1_readaddr(read_addr), .s2_readdata(ram_data),
        .s1_write(wen), .s1_writeaddr(write_addr), .s1_writedata(data)
    );
    VulROM #(.DataWidth(8), .AddrWidth(3), .ReadMemHPath("rom.hex")) rom (
        .clk, .rstn, .s1_readreq(ren), .s1_readaddr(read_addr), .s2_readdata(rom_data)
    );

    VulQueue #(.Width(8), .Depth(3)) fifo (
        .clk, .rstn, .enqready(q_ready), .deqready(q_valid), .enqnext_vld(q_push),
        .enqnext_data(data[0]), .deqnext_vld(q_pop), .deqnext_data(q_data), .clrnext(clear_all[0])
    );
    VulQueueMP #(.Width(8), .Depth(5), .EnqWidth(3), .DeqWidth(2)) batch_fifo (
        .clk, .rstn, .enqready(mp_ready), .deqready(mp_valid), .enqnext_vld(mp_push),
        .enqnext_data(lanes), .deqnext_vld(mp_pop), .deqnext_data(mp_data), .clrnext(clear_all[0])
    );
    wire [23:0] packed_lanes = {lanes[2], lanes[1], lanes[0]};
    VulAsyncQueue #(.Depth(5), .E(3), .D(2)) related (
        .clk, .rstn, .ready, .push(|mask), .mask, .in_data(packed_lanes),
        .valid(stream_valid), .pop(take), .out_data(stream_data)
    );
    VulCdcQueue #(.Depth(5), .E(3), .D(2)) crossing (
        .wclk, .rclk, .rstn, .ready(cdc_ready), .push(|cdc_mask), .mask(cdc_mask),
        .in_data(packed_lanes), .valid(cdc_valid), .pop(cdc_take), .out_data(cdc_data)
    );
endmodule
