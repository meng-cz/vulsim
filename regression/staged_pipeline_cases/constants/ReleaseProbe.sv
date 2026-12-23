`timescale 1ns/1ps
module ReleaseProbe;
    bit clk = 0;
    bit rstn = 0;
    wire [31:0] seed, stalled, sent, buffered, saved;
    Top_top dut(
        .clk(clk), .rstn(rstn),
        .seed_value__query__(seed), .stalled_value__query__(stalled),
        .sent_value__query__(sent), .buffered_value__query__(buffered),
        .saved_value__query__(saved)
    );
    initial begin
        repeat (2) begin
            rstn = 0;
            #5 clk = 1;
            #5 clk = 0;
            rstn = 1;
            for (int t = 0; t < 3; ++t) begin
                #5 clk = 1;
                #1;
                if (seed !== 47 || stalled !== 0 || sent !== 142 ||
                    buffered !== (t == 0 ? 0 : 47) || saved !== 42)
                    $fatal(1, "t=%0d seed=%0d stalled=%0d sent=%0d buffered=%0d saved=%0d",
                           t, seed, stalled, sent, buffered, saved);
                #4 clk = 0;
            end
        end
        $display("STAGED constants release PASS");
        $finish;
    end
endmodule
