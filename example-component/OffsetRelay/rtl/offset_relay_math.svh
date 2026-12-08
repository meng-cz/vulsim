function automatic logic [31:0] add_offset(
    input logic [31:0] value, offset, lane
);
    return value + offset + lane;
endfunction
