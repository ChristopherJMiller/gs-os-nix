// mmengine -- the card's modular-arithmetic engine (docs/ED25519.md "The engine").
//
// Arithmetic modulo any odd modulus of up to 4096 bits, on numbers of n 16-bit
// words (1 <= n <= 256) in an operand RAM of 4,096 words, run by programs from
// a ROM. Owner's call (D35): the engine is general -- Ed25519 is program 0, an
// RSA public-key operation program 1, X25519 and TLS later programs -- so
// nothing here knows 2^255 - 19.
//
//   MUL d, a, b   d = a b R^-1 mod M, R = 2^(16n): Montgomery's product,
//                 word-serial on three 18x18 DSP blocks (FIOS: a row of
//                 a[j] b[i] + m N[j] products a word a clock), then N
//                 subtracted once if the result reached it
//   ADD, SUB      d = a +/- b mod M, a word a clock, then N once if needed
//   MOV, LDK, LDW, EQ, and bit tests, loops, calls and branches
//
// The modulus M is one of the numbers in the RAM (SETM), and its Montgomery
// constant n' = -M^-1 mod 2^16 is computed here when it is set; R^2 mod M is
// a program's job (rtl/mm/rsa_pub.mm, r2mod). The ISA is in ED25519.md; the
// programs are rtl/mm/*.mm, assembled by scripts/mmasm.py into rtl/mm/rom.vh.
//
// The handshake: while idle, ld_we/ld_addr/ld_data write the RAM and rd_addr
// reads it (rd_data one clock later). A start pulse runs program `prog`: busy
// rises, verdict reads 8'hFF until the program sets it, and done rises when it
// halts and stays high until the next start. While busy the engine owns both
// RAM ports: loads are ignored and rd_data is not the host's.
`default_nettype none

module mmengine (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        start,
    input  wire [3:0]  prog,
    output wire        busy,
    output wire        done,
    output wire [7:0]  verdict,
    input  wire        ld_we,
    input  wire [11:0] ld_addr,
    input  wire [15:0] ld_data,
    input  wire [11:0] rd_addr,
    output wire [15:0] rd_data
);

    // --- The instruction set (scripts/mmasm.py reads these lines) ---------------
    // [31:26] opcode; d = [23:16], a = [15:8], b = [7:0] (registers: register r
    // is the n words at r << sh); addresses and immediates in the low bits.
    localparam [5:0] OP_HALT   = 6'd0,    // stop: done, verdict as it stands
                     OP_MUL    = 6'd1,    // d a b: d = a b R^-1 mod M
                     OP_ADD    = 6'd2,    // d a b: d = a + b mod M
                     OP_SUB    = 6'd3,    // d a b: d = a - b mod M
                     OP_MOV    = 6'd4,    // d a: d = a
                     OP_LDK    = 6'd5,    // d k: d = the n ROM words at k (low 16 bits each)
                     OP_LDW    = 6'd6,    // d imm16: d = imm16
                     OP_EQ     = 6'd7,    // a b: F = (a == b), all n words
                     OP_BT     = 6'd8,    // r bit12: F = bit `bit` of r
                     OP_BTI    = 6'd9,    // r: F = bit I of r
                     OP_BSI    = 6'd10,   // r: bit I of r = 1
                     OP_BCI    = 6'd11,   // r: bit I of r = 0
                     OP_LDI    = 6'd12,   // imm12: I = imm
                     OP_LDIW   = 6'd13,   // I = 16 n - 1, the top bit of a register
                     OP_LOOPI  = 6'd14,   // addr: if I != 0: I = I - 1, jump
                     OP_SETC   = 6'd15,   // imm13: C = imm
                     OP_SETCW  = 6'd16,   // C = n
                     OP_INCC   = 6'd17,   // C = C + 1
                     OP_DJNZ   = 6'd18,   // addr: C = C - 1; jump if C != 0
                     OP_JMP    = 6'd19,   // addr
                     OP_JT     = 6'd20,   // addr: jump if F
                     OP_JF     = 6'd21,   // addr: jump if not F
                     OP_CALL   = 6'd22,   // addr (four deep)
                     OP_RET    = 6'd23,
                     OP_WIDTH  = 6'd24,   // n9 sh4: n = [8:0], sh = [15:12]
                     OP_WIDTHR = 6'd25,   // r: n = word 0 of r, [8:0]
                     OP_SETM   = 6'd26,   // r: M = r; n' = -M[0]^-1 mod 2^16
                     OP_VERD   = 6'd27;   // imm8: verdict = imm

    localparam [3:0] S_IDLE   = 4'd0,
                     S_FETCH  = 4'd1,
                     S_DECODE = 4'd2,
                     S_EXEC   = 4'd3,
                     S_PASS   = 4'd4,     // one pass of words: x op y -> T
                     S_RED    = 4'd5,     // set up the pass that subtracts (adds) N
                     S_SEL    = 4'd6,     // choose the reduced or the unreduced result
                     S_COPY   = 4'd7,     // T -> the destination register
                     S_MUL    = 4'd8,     // Montgomery's rows
                     S_WRD    = 4'd9,     // read one word
                     S_WRD2   = 4'd10,
                     S_WWR    = 4'd11,    // write it back
                     S_NINV   = 4'd12,    // n' a bit a clock
                     S_EQ     = 4'd13;

    // --- Memories -----------------------------------------------------------------
    // The operand RAM: port A reads and writes, port B reads. 8 DP16KD: yosys
    // maps 4,096 words with two read ports onto 8 (with one, onto 4).
    reg  [15:0] ram [0:4095];
    reg  [15:0] qa, qb;
    reg  [11:0] ma_addr, mb_addr;
    reg         ma_we;
    reg  [15:0] ma_wd;
    always @(posedge clk) begin
        if (ma_we) ram[ma_addr] <= ma_wd;
        qa <= ram[ma_addr];
    end
    always @(posedge clk) qb <= ram[mb_addr];

    // T: Montgomery's running sum (region 0) and a pass's second result
    // (region 1), 256 words each.
    reg  [15:0] tram [0:511];
    reg  [15:0] tq;
    reg  [8:0]  t_raddr, t_waddr;
    reg         t_we;
    reg  [15:0] t_wd;
    always @(posedge clk) begin
        if (t_we) tram[t_waddr] <= t_wd;
        tq <= tram[t_raddr];
    end

    // The program ROM, rtl/mm/rom.vh (scripts/mmasm.py): code, then constants.
    reg  [31:0] rom [0:1023];
    reg  [31:0] rom_q;
    reg  [9:0]  rom_addr;
    integer     ri;
    initial begin
        for (ri = 0; ri < 1024; ri = ri + 1) rom[ri] = 32'd0;
`include "mm/rom.vh"
    end
    always @(posedge clk) rom_q <= rom[rom_addr];

    // --- Sequencer state ----------------------------------------------------------
    reg  [3:0]  state;
    reg         running, done_r;
    reg  [7:0]  verdict_r;
    reg  [9:0]  pc;
    /* verilator lint_off UNUSEDSIGNAL */
    reg  [31:0] ir;               // [25:24] spare
    /* verilator lint_on UNUSEDSIGNAL */
    reg  [9:0]  stack0, stack1, stack2, stack3;
    reg  [1:0]  sp;
    reg  [8:0]  nw;               // n, words a number
    reg  [3:0]  sh;               // register r is at r << sh
    reg  [11:0] mbase;            // the modulus M
    reg  [15:0] nprime;           // -M[0]^-1 mod 2^16
    reg  [11:0] ireg;             // I
    reg  [12:0] creg;             // C
    reg         flag;             // F
    reg  [11:0] ad, aa, ab;       // the instruction's registers, as addresses

    wire [5:0]  op = ir[31:26];

    // register r's first word: r << sh, within the 4,096 words
    function [11:0] rad(input [7:0] r, input [3:0] s);
        rad = {4'd0, r} << s;
    endfunction

    // --- A pass: for j < n, T[j] = x[j] op y[j] -------------------------------------
    // x from port A, T, the ROM or an immediate; y from port B or zero. A word
    // is issued a clock and its result written the next.
    localparam [1:0] X_RAM = 2'd0, X_T = 2'd1, X_ROM = 2'd2, X_IMM = 2'd3;
    reg  [1:0]  px_src;
    reg  [11:0] px_base;
    reg         py_on;
    reg  [11:0] py_base;
    reg         p_sub;            // x - y, else x + y
    reg         p_wr;             // write T region p_wreg
    reg         p_wreg;
    reg  [3:0]  p_next;
    reg  [8:0]  pj;               // the word issued
    reg  [8:0]  pj_d;             // the word in the second stage
    reg         p_iss, pv;
    reg         cy;               // the carry (for x - y: not a borrow)
    reg  [15:0] eq_acc;           // EQ: the bits that differed
    reg         hi;               // the first pass's carry, borrow or t's top word
    reg         two_pass;         // S_SEL: a second result to choose from
    reg         csel;             // S_COPY: T region to copy
    reg  [8:0]  cj, cj_d;
    reg         c_iss, cv;

    wire [15:0] px = (px_src == X_RAM) ? qa :
                     (px_src == X_T)   ? tq :
                     (px_src == X_ROM) ? rom_q[15:0] :
                     ((pj_d == 9'd0) ? ir[15:0] : 16'd0);
    wire [15:0] py = py_on ? qb : 16'd0;
    wire [16:0] psum = {1'b0, px} + {1'b0, p_sub ? ~py : py} + {16'd0, cy};

    // --- Montgomery's rows (FIOS) ------------------------------------------------
    // For each word b[i] of b: m = (t[0] + a[0] b[i]) n' mod 2^16, then for each
    // j, t[j-1] = (t[j] + a[j] b[i] + m N[j] + carry) mod 2^16 -- the word that
    // falls off the bottom of t + a b[i] + m N is zero by the choice of m. t < 2N
    // after every row; its top word is tn. Issue slots, one a clock:
    //   RS  row start: a[0] (port A), b[i] (port B), t[0]
    //   W   a word: a[j] (port A), N[j] (port B), t[j]
    //   RE  row end: t[n-1] = tn + carry, tn = the rest
    // RS, a bubble, W 0 .. n-1, then RE of this row with RS of the next in one
    // slot (n >= 5), or RE, three bubbles and RS (n < 5: t[0] or t[n-1] would
    // be read before this row has written it). Stages: II multiplies, III adds
    // the two products and t[j] (or makes m), IV adds the carry and writes T.
    localparam [2:0] P_RS = 3'd0, P_BUB = 3'd1, P_W = 3'd2, P_RE = 3'd3,
                     P_DR = 3'd4, P_LAST = 3'd5, P_FIN = 3'd6;
    reg  [2:0]  mph;
    reg  [8:0]  mi, mj;
    reg         re_pend;
    reg  [1:0]  dcnt;
    reg  [15:0] bi, m;
    reg  [31:0] pa, pn;
    reg  [15:0] tr;
    reg  [33:0] s1;
    reg  [18:0] carry;
    reg  [1:0]  tn;
    reg         s2_rs, s2_w, s2_re, s2_first, s3_rs, s3_w, s3_re, s4_w, s4_re;
    reg  [8:0]  s2_j, s3_j, s4_j;

    wire        iss_rs = (state == S_MUL) && (mph == P_RS);
    wire        iss_w  = (state == S_MUL) && (mph == P_W);
    wire        iss_re = (state == S_MUL) && (((mph == P_RS) && re_pend) || (mph == P_RE) || (mph == P_LAST));
    wire [15:0] mul_y  = s2_rs ? qb : bi;
    wire [15:0] m_u    = pa[15:0] + tr;
    wire [15:0] m_new  = m_u * nprime;                 // the low half only
    wire [34:0] s4     = {1'b0, s1} + {16'd0, (s4_j == 9'd0) ? 19'd0 : carry};
    /* verilator lint_off UNUSEDSIGNAL */
    wire [19:0] se     = {18'd0, tn} + {1'b0, carry};  // < 2^18
    /* verilator lint_on UNUSEDSIGNAL */
    wire [8:0]  nw_m1  = nw - 9'd1;
    /* verilator lint_off UNUSEDSIGNAL */
    wire [12:0] top_bit = {nw, 4'h0} - 13'd1;        // 16 n - 1 < 4096
    /* verilator lint_on UNUSEDSIGNAL */

    // --- n' -----------------------------------------------------------------------
    // x such that M[0] x = -1 mod 2^16, a bit a clock: bit k of x is set when
    // bit k of the running product is clear, and adding M[0] << k sets it.
    reg  [15:0] nacc, nsh;
    reg  [3:0]  nk;

    // --- One word: BT, BTI, BSI, BCI, WIDTHR, SETM ----------------------------------
    reg  [11:0] waddr;
    reg  [3:0]  wbit;
    reg  [15:0] wdata;

    // --- The RAM ports, by state ---
    always @(*) begin
        ma_addr  = ld_addr;
        ma_we    = 1'b0;
        ma_wd    = ld_data;
        mb_addr  = rd_addr;
        t_raddr  = 9'd0;
        t_waddr  = 9'd0;
        t_we     = 1'b0;
        t_wd     = 16'd0;
        rom_addr = pc;
        if (!running) begin
            ma_we = ld_we;
        end else begin
            case (state)
                S_PASS: begin
                    ma_addr  = px_base + {3'd0, pj};
                    mb_addr  = py_base + {3'd0, pj};
                    t_raddr  = {px_base[8], pj[7:0]};
                    rom_addr = px_base[9:0] + {1'b0, pj};
                    t_we     = pv && p_wr;
                    t_waddr  = {p_wreg, pj_d[7:0]};
                    t_wd     = psum[15:0];
                end
                S_COPY: begin
                    t_raddr = {csel, cj[7:0]};
                    ma_addr = ad + {3'd0, cj_d};
                    ma_we   = cv;
                    ma_wd   = tq;
                end
                S_MUL: begin
                    if (iss_rs) begin
                        ma_addr = aa;
                        mb_addr = ab + {3'd0, mi};
                        t_raddr = 9'd0;
                    end else if (iss_w) begin
                        ma_addr = aa + {3'd0, mj};
                        mb_addr = mbase + {3'd0, mj};
                        t_raddr = {1'b0, mj[7:0]};
                    end
                    if (s4_w && s4_j != 9'd0) begin
                        t_we    = 1'b1;
                        t_waddr = {1'b0, s4_j[7:0] - 8'd1};
                        t_wd    = s4[15:0];
                    end else if (s4_re) begin
                        t_we    = 1'b1;
                        t_waddr = {1'b0, nw_m1[7:0]};
                        t_wd    = se[15:0];
                    end
                end
                S_WRD: ma_addr = waddr;
                S_WWR: begin
                    ma_addr = waddr;
                    ma_we   = 1'b1;
                    ma_wd   = wdata;
                end
                default: ;
            endcase
        end
    end

    assign busy    = running;
    assign done    = done_r;
    assign verdict = verdict_r;
    assign rd_data = qb;

    always @(posedge clk) begin
        if (!rst_n) begin
            state     <= S_IDLE;
            running   <= 1'b0;
            done_r    <= 1'b0;
            verdict_r <= 8'hFF;
        end else begin
            case (state)
                S_IDLE: begin
                    if (start) begin
                        running   <= 1'b1;
                        done_r    <= 1'b0;
                        verdict_r <= 8'hFF;
                        pc        <= {6'd0, prog};
                        sp        <= 2'd0;
                        flag      <= 1'b0;
                        nw        <= 9'd16;
                        sh        <= 4'd4;
                        state     <= S_FETCH;
                    end
                end

                S_FETCH: begin
                    pc    <= pc + 10'd1;
                    state <= S_DECODE;
                end

                S_DECODE: begin
                    ir       <= rom_q;
                    ad       <= rad(rom_q[23:16], sh);
                    aa       <= rad(rom_q[15:8], sh);
                    ab       <= rad(rom_q[7:0], sh);
                    two_pass <= 1'b0;
                    state    <= S_EXEC;
                end

                S_EXEC: begin
                    state <= S_FETCH;
                    case (op)
                        OP_HALT: begin
                            running <= 1'b0;
                            done_r  <= 1'b1;
                            state   <= S_IDLE;
                        end
                        OP_MUL: begin
                            s2_rs   <= 1'b0;
                            s2_w    <= 1'b0;
                            s2_re   <= 1'b0;
                            s3_rs   <= 1'b0;
                            s3_w    <= 1'b0;
                            s3_re   <= 1'b0;
                            s4_w    <= 1'b0;
                            s4_re   <= 1'b0;
                            mph     <= P_RS;
                            mi      <= 9'd0;
                            mj      <= 9'd0;
                            re_pend <= 1'b0;
                            tn      <= 2'd0;
                            state   <= S_MUL;
                        end
                        OP_ADD, OP_SUB, OP_MOV, OP_LDK, OP_LDW, OP_EQ: begin
                            // one pass into T region 0: a op b, a, k's words, imm;
                            // EQ only notes which bits differ
                            px_src  <= (op == OP_LDK) ? X_ROM : (op == OP_LDW) ? X_IMM : X_RAM;
                            px_base <= (op == OP_LDK) ? ir[11:0] : aa;
                            py_on   <= (op == OP_ADD) || (op == OP_SUB) || (op == OP_EQ);
                            py_base <= ab;
                            p_sub   <= (op == OP_SUB);
                            cy      <= (op == OP_SUB);
                            p_wr    <= (op != OP_EQ);
                            p_wreg  <= 1'b0;
                            p_next  <= (op == OP_EQ) ? S_EQ :
                                       (op == OP_ADD || op == OP_SUB) ? S_RED : S_SEL;
                            pj      <= 9'd0;
                            p_iss   <= 1'b1;
                            pv      <= 1'b0;
                            eq_acc  <= 16'd0;
                            state   <= S_PASS;
                        end
                        OP_BT: begin
                            waddr <= ad + {4'd0, ir[11:4]};
                            wbit  <= ir[3:0];
                            state <= S_WRD;
                        end
                        OP_BTI, OP_BSI, OP_BCI: begin
                            waddr <= ad + {4'd0, ireg[11:4]};
                            wbit  <= ireg[3:0];
                            state <= S_WRD;
                        end
                        OP_WIDTHR, OP_SETM: begin
                            waddr <= ad;
                            mbase <= (op == OP_SETM) ? ad : mbase;
                            state <= S_WRD;
                        end
                        OP_LDI:   ireg <= ir[11:0];
                        OP_LDIW:  ireg <= top_bit[11:0];
                        OP_LOOPI: if (ireg != 12'd0) begin
                                      ireg <= ireg - 12'd1;
                                      pc   <= ir[9:0];
                                  end
                        OP_SETC:  creg <= ir[12:0];
                        OP_SETCW: creg <= {4'd0, nw};
                        OP_INCC:  creg <= creg + 13'd1;
                        OP_DJNZ: begin
                            creg <= creg - 13'd1;
                            if (creg != 13'd1) pc <= ir[9:0];
                        end
                        OP_JMP: pc <= ir[9:0];
                        OP_JT:  if (flag) pc <= ir[9:0];
                        OP_JF:  if (!flag) pc <= ir[9:0];
                        OP_CALL: begin
                            case (sp)
                                2'd0: stack0 <= pc;
                                2'd1: stack1 <= pc;
                                2'd2: stack2 <= pc;
                                default: stack3 <= pc;
                            endcase
                            sp <= sp + 2'd1;
                            pc <= ir[9:0];
                        end
                        OP_RET: begin
                            case (sp - 2'd1)
                                2'd0: pc <= stack0;
                                2'd1: pc <= stack1;
                                2'd2: pc <= stack2;
                                default: pc <= stack3;
                            endcase
                            sp <= sp - 2'd1;
                        end
                        OP_WIDTH: begin
                            nw <= ir[8:0];
                            sh <= ir[15:12];
                        end
                        OP_VERD: verdict_r <= ir[7:0];
                        default: begin                    // not an instruction: stop
                            running <= 1'b0;
                            done_r  <= 1'b1;
                            state   <= S_IDLE;
                        end
                    endcase
                end

                // ---- a pass ----
                S_PASS: begin
                    pv   <= p_iss;
                    pj_d <= pj;
                    if (p_iss) begin
                        if (pj == nw_m1) p_iss <= 1'b0;
                        pj <= pj + 9'd1;
                    end
                    if (pv) begin
                        cy     <= psum[16];
                        eq_acc <= eq_acc | (px ^ py);
                    end
                    if (!p_iss && !pv) state <= p_next;
                end

                S_RED: begin
                    // ADD: a + b overflowed or reaches N; SUB: a - b borrowed.
                    // MUL set hi itself. Then t - N (t + N for SUB) into region 1.
                    if (op != OP_MUL) hi <= (op == OP_SUB) ? ~cy : cy;
                    two_pass <= 1'b1;
                    px_src   <= X_T;
                    px_base  <= 12'd0;
                    py_on    <= 1'b1;
                    py_base  <= mbase;
                    p_sub    <= (op != OP_SUB);
                    cy       <= (op != OP_SUB);
                    p_wr     <= 1'b1;
                    p_wreg   <= 1'b1;
                    p_next   <= S_SEL;
                    pj       <= 9'd0;
                    p_iss    <= 1'b1;
                    pv       <= 1'b0;
                    state    <= S_PASS;
                end

                S_SEL: begin
                    // Region 1 when: SUB borrowed; ADD or MUL reached N (a carry
                    // out, or t - N did not borrow).
                    csel  <= two_pass && ((op == OP_SUB) ? hi : (hi || cy));
                    cj    <= 9'd0;
                    c_iss <= 1'b1;
                    cv    <= 1'b0;
                    state <= S_COPY;
                end

                S_COPY: begin
                    cv   <= c_iss;
                    cj_d <= cj;
                    if (c_iss) begin
                        if (cj == nw_m1) c_iss <= 1'b0;
                        cj <= cj + 9'd1;
                    end
                    if (!c_iss && !cv) state <= S_FETCH;
                end

                S_EQ: begin
                    flag  <= (eq_acc == 16'd0);
                    state <= S_FETCH;
                end

                // ---- Montgomery's rows ----
                S_MUL: begin
                    // issue
                    case (mph)
                        P_RS: begin
                            re_pend <= 1'b0;
                            mph     <= P_BUB;
                        end
                        P_BUB: begin
                            mj  <= 9'd0;
                            mph <= P_W;
                        end
                        P_W: begin
                            mj <= mj + 9'd1;
                            if (mj == nw_m1) begin
                                if (mi == nw_m1) begin
                                    mph <= P_LAST;
                                end else if (nw >= 9'd5) begin
                                    mi      <= mi + 9'd1;
                                    re_pend <= 1'b1;
                                    mph     <= P_RS;
                                end else begin
                                    mph <= P_RE;
                                end
                            end
                        end
                        P_RE: begin
                            dcnt <= 2'd2;
                            mph  <= P_DR;
                        end
                        P_DR: begin
                            dcnt <= dcnt - 2'd1;
                            if (dcnt == 2'd0) begin
                                mi  <= mi + 9'd1;
                                mph <= P_RS;
                            end
                        end
                        P_LAST: begin
                            dcnt <= 2'd3;
                            mph  <= P_FIN;
                        end
                        default: begin                    // P_FIN: the last RE written
                            dcnt <= dcnt - 2'd1;
                            if (dcnt == 2'd0) begin
                                hi    <= tn[0];
                                state <= S_RED;           // Montgomery's last step: t < 2N, so N at most once
                            end
                        end
                    endcase

                    // stage II: the products
                    s2_rs    <= iss_rs;
                    s2_w     <= iss_w;
                    s2_re    <= iss_re;
                    s2_j     <= mj;
                    s2_first <= (mi == 9'd0);
                    if (s2_rs) bi <= qb;
                    pa <= {16'd0, qa} * {16'd0, mul_y};
                    pn <= {16'd0, qb} * {16'd0, m};
                    tr <= s2_first ? 16'd0 : tq;

                    // stage III: m, or the products and t[j] summed
                    s3_rs <= s2_rs;
                    s3_w  <= s2_w;
                    s3_re <= s2_re;
                    s3_j  <= s2_j;
                    if (s3_rs) m <= m_new;
                    s1 <= {2'd0, pa} + {2'd0, pn} + {18'd0, tr};

                    // stage IV: the carry in, a word of t out (or the row's end)
                    s4_w  <= s3_w;
                    s4_re <= s3_re;
                    s4_j  <= s3_j;
                    if (s4_w)  carry <= s4[34:16];
                    if (s4_re) tn    <= se[17:16];
                end

                // ---- one word ----
                S_WRD: state <= S_WRD2;

                S_WRD2: begin
                    state <= S_FETCH;
                    case (op)
                        OP_BT, OP_BTI: flag <= qa[wbit];
                        OP_BSI: begin
                            wdata        <= qa;
                            wdata[wbit]  <= 1'b1;
                            state        <= S_WWR;
                        end
                        OP_BCI: begin
                            wdata        <= qa;
                            wdata[wbit]  <= 1'b0;
                            state        <= S_WWR;
                        end
                        OP_WIDTHR: nw <= qa[8:0];
                        default: begin                    // OP_SETM: n' from M[0]
                            nsh    <= qa;
                            nacc   <= 16'd0;
                            nprime <= 16'd0;
                            nk     <= 4'd0;
                            state  <= S_NINV;
                        end
                    endcase
                end

                S_WWR: state <= S_FETCH;

                S_NINV: begin
                    if (!nacc[nk]) begin
                        nacc       <= nacc + nsh;
                        nprime[nk] <= 1'b1;
                    end
                    nsh <= nsh << 1;
                    nk  <= nk + 4'd1;
                    if (nk == 4'd15) state <= S_FETCH;
                end

                default: state <= S_IDLE;
            endcase
        end
    end

endmodule

`default_nettype wire
