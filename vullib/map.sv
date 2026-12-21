`timescale 1ns/1ps

module VulMap #(
    parameter int Sets = 1, Ways = 1, KW = 1, VW = 1, HW = 1,
    parameter int ReadPorts = 1, WritePorts = 1,
    parameter int Policy = 0,
    parameter bit Sync = 0, WriteFirst = 0, HasValue = 1, UseTag = 0
) (
    input logic clk, rstn,
    input logic ren [ReadPorts],
    input logic [KW-1:0] rkey [ReadPorts],
    input logic [HW-1:0] rhash [ReadPorts],
    output logic hit [ReadPorts],
    output logic [VW-1:0] rdata [ReadPorts],
    input logic wen [WritePorts], erase [WritePorts], clear_all [WritePorts],
    input logic [KW-1:0] wkey [WritePorts],
    input logic [HW-1:0] whash [WritePorts],
    input logic [VW-1:0] wdata [WritePorts]
);
    localparam int FIFO = 0, MRU = 2;
    localparam int AW = Ways > 1 ? $clog2(Ways) : 1;
    localparam int HashBits = HW > 32 ? HW : 32;
    typedef logic [Ways-1:0][AW-1:0] ranks_t;
    // Only short custom hashes need a separate tag. Never use a hash
    // collision as proof of equality, even in a single-set table.
    localparam int TW = UseTag ? HW : 1;
    typedef logic [Ways-1:0][KW-1:0] key_row_t;
    typedef logic [Ways-1:0][TW-1:0] tag_row_t;
    typedef logic [Ways-1:0][VW-1:0] value_row_t;
    logic [Ways-1:0] valid [Sets], valid_d [Sets];
    tag_row_t tags [Sets], tags_d [Sets];
    key_row_t keys [Sets], keys_d [Sets];
    value_row_t values [Sets], values_d [Sets];
    ranks_t age [Sets], next_age [Sets];
    wire [31:0] rs [ReadPorts], ws [WritePorts];

    function automatic ranks_t promote(input ranks_t ranks, input int way);
        ranks_t updated;
        updated = ranks;
        for (int i = 0; i < Ways; i++)
            if (ranks[i] < ranks[way]) updated[i] = ranks[i] + 1'b1;
        updated[way] = '0;
        return updated;
    endfunction

    for (genvar p = 0; p < WritePorts; p++)
        assign ws[p] = 32'(HashBits'(whash[p]) % HashBits'(Sets));

    // Work on a row-local copy. Each write port observes all lower-numbered writes.
    for (genvar s = 0; s < Sets; s++) begin : rows
        always_comb begin
            ranks_t selection;
            int way;
            logic matched;
            selection = age[s];
            next_age[s] = age[s];
            valid_d[s] = valid[s];
            tags_d[s] = tags[s];
            keys_d[s] = keys[s];
            values_d[s] = values[s];
            // Only the committed ranks include this cycle's read promotions.
            for (int p = 0; p < ReadPorts; p++) begin
                for (int i = 0; i < Ways; i++) begin
                    if (Policy != FIFO && ren[p] && rs[p] == s &&
                        valid[s][i] && (!UseTag || tags[s][i] == TW'(rhash[p])) &&
                        keys[s][i] == rkey[p])
                        next_age[s] = promote(next_age[s], i);
                end
            end
            for (int p = 0; p < WritePorts; p++) begin
                way = 0;
                matched = 0;
                if (clear_all[p]) begin
                    valid_d[s] = '0;
                end else if (ws[p] == s && (wen[p] || erase[p])) begin
                    // Prefer a match, then the lowest free slot, then the policy victim.
                    for (int i = 0; i < Ways; i++)
                        if (selection[i] == AW'(Policy == MRU ? 0 : Ways-1)) way = i;
                    for (int i = Ways-1; i >= 0; i--)
                        if (!valid_d[s][i]) way = i;
                    for (int i = 0; i < Ways; i++) begin
                        if (valid_d[s][i] && (!UseTag || tags_d[s][i] == TW'(whash[p])) &&
                            keys_d[s][i] == wkey[p]) begin
                            matched = 1;
                            way = i;
                        end
                    end
                    if (wen[p]) begin
                        valid_d[s][way] = 1;
                        if (UseTag) tags_d[s][way] = TW'(whash[p]);
                        keys_d[s][way] = wkey[p];
                        if (HasValue) values_d[s][way] = wdata[p];
                        if (Policy != FIFO || !matched) begin
                            selection = promote(selection, way);
                            next_age[s] = promote(next_age[s], way);
                        end
                    end else if (matched) valid_d[s][way] = 0;
                end
            end
        end
        always_ff @(posedge clk) begin
            if (!rstn) begin
                for (int i = 0; i < Ways; i++) begin
                    valid[s][i] <= 0;
                    age[s][i] <= AW'(i);
                end
            end else begin
                valid[s] <= valid_d[s];
                age[s] <= next_age[s];
            end
        end
        // Payloads stay at the selected set/way. Only validity needs reset.
        always_ff @(posedge clk) keys[s] <= keys_d[s];
        if (UseTag) begin : tag_store
            always_ff @(posedge clk) tags[s] <= tags_d[s];
        end else assign tags[s] = '0;
        if (HasValue) begin : value_store
            always_ff @(posedge clk) values[s] <= values_d[s];
        end else assign values[s] = '0;
    end

    for (genvar p = 0; p < ReadPorts; p++) begin : reads
        assign rs[p] = 32'(HashBits'(rhash[p]) % HashBits'(Sets));
        localparam bit Bypass = Sync && WriteFirst;
        wire [Ways-1:0] live = Bypass ? valid_d[rs[p]] : valid[rs[p]];
        wire tag_row_t tag_row = Bypass ? tags_d[rs[p]] : tags[rs[p]];
        wire key_row_t key_row = Bypass ? keys_d[rs[p]] : keys[rs[p]];
        wire value_row_t value_row = Bypass ? values_d[rs[p]] : values[rs[p]];
        logic found;
        logic [VW-1:0] data;
        always_comb begin
            found = 0;
            data = '0;
            for (int i = 0; i < Ways; i++) begin
                if (ren[p] && live[i] && (!UseTag || tag_row[i] == TW'(rhash[p])) &&
                    key_row[i] == rkey[p]) begin
                    found = 1;
                    if (HasValue) data = value_row[i];
                end
            end
        end
        if (Sync) begin
            always_ff @(posedge clk) begin
                hit[p] <= rstn && found;
                rdata[p] <= rstn ? data : '0;
            end
        end else begin
            assign hit[p] = found;
            assign rdata[p] = data;
        end
    end
endmodule
