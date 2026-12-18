`timescale 1ns/1ps

module demo #(
    parameter int WIDTH = 8,
    parameter logic [WIDTH-1:0] RESET = '0
) (
    input  logic             clk,
    input  logic             rst_n,
    input  logic [WIDTH-1:0] din,
    output logic [WIDTH-1:0] dout
);
    typedef enum logic [1:0] { IDLE, RUN, DONE } state_t;
    state_t state, next;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= IDLE;
            dout  <= '0;
        end else begin
            state <= next;
            dout  <= din ^ {WIDTH{1'b1}};
        end
    end

    always_comb begin
        next = state;
        case (state)
            IDLE: if (din[0]) next = RUN;
            RUN:  next = (din == 8'hff) ? DONE : RUN;
            DONE: next = IDLE;
            default: next = IDLE;
        endcase
    end

    // line comment
    /* multi-line
       comment */
    function automatic logic parity(input logic [WIDTH-1:0] v);
        parity = ^v;
    endfunction

    assert property (@(posedge clk) !$isunknown(din));

    if (GEN) my_mod #(.W(8)) u_inst (.a(din));

`ifdef SIM
    initial $display("demo %0d", WIDTH);
`endif
endmodule

module imported_demo
    import pkg::*;
#(parameter int W = 16)
(
    input logic clk
);
endmodule

module imported_no_ports import pkg::*;
endmodule
