; rsa_pub.mm -- program 1, RSA_PUB: s^65537 mod N for an odd N of up to 4096
; bits, the RSA public-key operation (docs/ED25519.md "The engine"). No verb
; calls it yet (TLS will); it is here so that the engine is proven general, not
; promised: `just test-mm` runs it on RSA-2048 and RSA-4096 signatures from
; cache.nixos.org's chain (tests/vectors/rsa.txt).
;
; The RAM, registers of 256 words (register r is words 256r .. 256r + 255):
;   word 0         n, N's length in 16-bit words (1-256); N's top word not zero
;   words 256..    N, least significant word first
;   words 512..    s (below N)
;   words 768..    s^65537 mod N, when it halts with verdict 0
;
; Also r2mod, which every program calls for its Montgomery constant.

.entry 1 rsa_pub

.reg HDR    0
.reg N      1
.reg SIG    2
.reg OUT    3
.reg MOD    4           ; the modulus, by convention, for r2mod
.reg RR     5           ; R^2 mod M, r2mod's answer
.reg RX     6
.reg RY     7
.reg RONE   8

rsa_pub:
        WIDTH   1, 8            ; registers of 256 words
        WIDTHR  HDR             ; n from word 0
        MOV     MOD, N
        SETM    MOD
        CALL    r2mod
        MUL     RX, SIG, RR     ; s R mod N
        MOV     RY, RX
        SETC    16
rsq:    MUL     RY, RY, RY
        DJNZ    rsq             ; s^65536 R
        MUL     RY, RY, RX      ; s^65537 R
        LDW     RONE, 1
        MUL     OUT, RY, RONE   ; s^65537 mod N
        VERD    0
        HALT

; RR = R^2 mod M, R = 2^(16n), for M in MOD (odd, set with SETM, its top word
; not zero): the constant that takes a number into Montgomery form (MUL x, RR).
; 2^I < M for I = M's top bit; doubled mod M n + 1 + (16n - 1 - I) times, it
; is 2^(17n) mod M = 2^n R mod M, Montgomery's form of 2^n; squared four
; times (MUL), Montgomery's form of 2^(16n) = R, which is R^2 mod M.
r2mod:  LDW     RR, 0
        LDIW                    ; I = 16n - 1
        SETCW
        INCC                    ; C = n + 1
r2top:  BTI     MOD
        JT      r2one
        INCC                    ; a doubling more for each clear bit above M's top bit
        LOOPI   r2top
r2one:  BSI     RR              ; RR = 2^I
r2dbl:  ADD     RR, RR, RR
        DJNZ    r2dbl
        MUL     RR, RR, RR
        MUL     RR, RR, RR
        MUL     RR, RR, RR
        MUL     RR, RR, RR
        RET
