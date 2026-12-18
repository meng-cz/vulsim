`timescale 1ns/1ps

module VulIDPool #(
    parameter int Size = 1, AllocPorts = 1, FreePorts = 1,
    parameter bit RoundRobin = 0, FreeFirst = 1
) (
    input logic clk, rstn,
    input logic request [AllocPorts],
    output logic granted [AllocPorts],
    output logic [31:0] result [AllocPorts],
    input logic release_en [FreePorts],
    input logic [31:0] release_id [FreePorts],
    output logic freed [FreePorts],
    input logic clear_all [1],
    output wire [31:0] count [1]
);
    localparam int IW = Size > 1 ? $clog2(Size) : 1;
    localparam int CW = $clog2(Size + 1);
    logic [Size-1:0] busy, busy_d, returning;
    logic [IW-1:0] cursor, cursor_d;
    logic [CW-1:0] remaining, remaining_d;
    logic grant_d [AllocPorts], freed_d [FreePorts];
    logic [31:0] result_d [AllocPorts];
    assign count[0] = 32'(remaining);

    always_comb begin
        returning = '0;
        remaining_d = remaining;
        cursor_d = cursor;
        // A free must refer to an old owner. Check the full ID before narrowing.
        for (int p = 0; p < FreePorts; ++p) begin
            logic [IW-1:0] id;
            id = IW'(release_id[p]);
            freed_d[p] = release_en[p] && release_id[p] < Size && busy[id] && !returning[id];
            if (freed_d[p]) begin
                returning[id] = 1;
                remaining_d = remaining_d + 1'b1;
            end
        end
        busy_d = FreeFirst ? busy & ~returning : busy;
        for (int p = 0; p < AllocPorts; ++p) begin
            int chosen;
            chosen = 0;
            grant_d[p] = request[p] && !(&busy_d);
            // Lowest free ID is the wraparound fallback.
            for (int i = Size - 1; i >= 0; --i)
                if (!busy_d[i]) chosen = i;
            if (RoundRobin)
                for (int i = Size - 1; i >= 0; --i)
                    if (!busy_d[i] && i >= int'(cursor_d)) chosen = i;
            result_d[p] = grant_d[p] ? chosen : 0;
            if (grant_d[p]) begin
                busy_d[chosen] = 1;
                remaining_d = remaining_d - 1'b1;
                if (RoundRobin) cursor_d = chosen == Size - 1 ? '0 : IW'(chosen + 1);
            end
        end
        if (!FreeFirst) busy_d = busy_d & ~returning;
        if (!rstn || clear_all[0]) begin
            busy_d = '0;
            remaining_d = CW'(Size);
            cursor_d = '0;
            for (int p = 0; p < AllocPorts; ++p) begin
                grant_d[p] = 0;
                result_d[p] = 0;
            end
            for (int p = 0; p < FreePorts; ++p) freed_d[p] = 0;
        end
    end

    always_ff @(posedge clk) begin
        busy <= busy_d;
        remaining <= remaining_d;
        cursor <= cursor_d;
        granted <= grant_d;
        result <= result_d;
        freed <= freed_d;
    end
endmodule
