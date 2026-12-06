; ed25519_verify.mm -- program 0, ED25519_VERIFY: libsodium's rules 5 and 6
; (docs/ED25519.md): decode A to -A, R' = [S]B + [k](-A), encode R', compare
; it with R byte for byte. The 65816 has done rules 1-4 and computed
; k = SHA-512(R || A || M) mod L; it loads A, R, S and k into words 0-63, each
; little-endian (word i = encoding bytes 2i and 2i + 1). The verdict: 0 ok,
; 1 a-invalid (A has no x), 2 mismatch.
;
; The field is the engine's general arithmetic with M = p = 2^255 - 19: n = 16
; words, every value in Montgomery form (x R mod p, R = 2^256) and fully
; reduced, so two values are equal exactly when their words are. Points are
; extended twisted-Edwards coordinates (X : Y : Z : T), x = X/Z, y = Y/Z,
; xy = T/Z, a = -1; the formulas are Hisil-Wong-Carter-Dawson 2008's
; (dbl-2008-hwcd, add-2008-hwcd-3: complete for a = -1 and d not a square).
; Measured cycles a check: ED25519.md "The engine".

.entry 0 ed25519_verify

; The inputs (registers of 16 words: register r is words 16r .. 16r + 15).
.reg A      0
.reg R      1
.reg S      2
.reg K      3
; MOD 4 and RR 5: rsa_pub.mm's r2mod.
.reg ONE    6           ; 1
.reg ONEM   7           ; 1, Montgomery
.reg ZERO   8
.reg DM     9           ; d
.reg D2M    10          ; 2d
.reg SQM    11          ; sqrt(-1)
.reg BXM    12          ; B
.reg BYM    13
.reg W      14          ; scratch
.reg Y      15          ; decoding A
.reg YM     16
.reg U      17
.reg V      18
.reg V3     19
.reg X      20
.reg VXX    21
.reg NU     22
.reg XC     23
.reg ZP     24          ; pow250: z in, T0 = z^(2^250 - 1) and Z11 = z^11 out
.reg T0     25
.reg T1     26
.reg T2     27
.reg Z11    28
.reg QYMX   30          ; -A, cached for addition: (Y - X, Y + X, 2d T, 2 Z)
.reg QYPX   31
.reg QT2D   32
.reg QZ2    33
.reg BYMX   34          ; B, cached
.reg BYPX   35
.reg BT2D   36
.reg BZ2    37
.reg CYMX   38          ; B - A, cached
.reg CYPX   39
.reg CT2D   40
.reg CZ2    41
.reg PYMX   42          ; the point padd adds
.reg PYPX   43
.reg PT2D   44
.reg PZ2    45
.reg AX     46          ; the accumulator
.reg AY     47
.reg AZ     48
.reg AT     49
.reg TA     50          ; the formulas' temporaries
.reg TB     51
.reg TC     52
.reg TD     53
.reg TE     54
.reg TF     55
.reg TG     56
.reg TH     57
.reg ZI     58          ; encoding
.reg XR     59
.reg YR     60

; Constants, least significant word first. p, d and B are RFC 8032 section 5.1
; (d = -121665/121666 mod p; B = (x, 4/5) with x even); sqrt(-1) is
; 2^((p - 1)/4) mod p (RFC 8032 section 5.1.3), libsodium's fe25519_sqrtm1.
.const P      16 0x7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffed
.const D      16 0x52036cee2b6ffe738cc740797779e89800700a4d4141d8ab75eb4dca135978a3
.const SQRTM1 16 0x2b8324804fc1df0b2b4d00993dfbd7a72f431806ad2fe478c4ee1b274a0ea0b0
.const BX     16 0x216936d3cd6e53fec0a4e231fdd6dc5c692cc7609525a7b2c9562d608f25d51a
.const BY     16 0x6666666666666666666666666666666666666666666666666666666666666658

ed25519_verify:
        WIDTH   16, 4           ; 16 words a number, registers of 16 words
        LDK     MOD, P
        SETM    MOD             ; M = p, n' from its low word
        CALL    r2mod           ; RR = R^2 mod p
        LDW     ONE, 1
        LDW     ZERO, 0
        MUL     ONEM, ONE, RR
        LDK     W, D
        MUL     DM, W, RR
        ADD     D2M, DM, DM
        LDK     W, SQRTM1
        MUL     SQM, W, RR
        LDK     W, BX
        MUL     BXM, W, RR
        LDK     W, BY
        MUL     BYM, W, RR

; Rule 5: A to -A, libsodium's ge25519_frombytes_negate_vartime. y is A
; without its sign bit; u = y^2 - 1, v = d y^2 + 1;
; x = u v^3 (u v^7)^((p - 5)/8); if v x^2 = u, x stands, if v x^2 = -u,
; x = x sqrt(-1), else A does not decode. Then x = -x if x's parity is the
; sign bit.
        MOV     Y, A
        LDI     255
        BCI     Y
        MUL     YM, Y, RR       ; y < 2^255 < R: MUL reduces it
        MUL     U, YM, YM
        MUL     V, U, DM        ; d y^2
        SUB     U, U, ONEM      ; u
        ADD     V, V, ONEM      ; v
        MUL     V3, V, V
        MUL     V3, V3, V       ; v^3
        MUL     ZP, V3, V3
        MUL     ZP, ZP, V
        MUL     ZP, ZP, U       ; u v^7
        CALL    pow250
        MUL     T0, T0, T0
        MUL     T0, T0, T0
        MUL     T0, T0, ZP      ; (u v^7)^(2^252 - 3), (p - 5)/8 = 2^252 - 3
        MUL     X, T0, V3
        MUL     X, X, U         ; x
        MUL     VXX, X, X
        MUL     VXX, VXX, V     ; v x^2
        EQ      VXX, U
        JT      root
        SUB     NU, ZERO, U
        EQ      VXX, NU
        JF      a_invalid
        MUL     X, X, SQM
root:   MUL     XC, X, ONE      ; x itself, below p: its parity
        BT      XC, 0
        JT      x_odd
        BT      A, 255          ; x even: -x when the sign bit is clear
        JT      decoded
        JMP     negate
x_odd:  BT      A, 255          ; x odd: -x when the sign bit is set
        JF      decoded
negate: SUB     X, ZERO, X
decoded:

; -A = (X, YM, 1, X YM) and B = (BXM, BYM, 1, BXM BYM), cached.
        SUB     QYMX, YM, X
        ADD     QYPX, YM, X
        MUL     W, X, YM
        MUL     QT2D, W, D2M
        ADD     QZ2, ONEM, ONEM
        SUB     BYMX, BYM, BXM
        ADD     BYPX, BYM, BXM
        MUL     W, BXM, BYM
        MUL     BT2D, W, D2M
        ADD     BZ2, ONEM, ONEM
; B - A = B + (-A), cached.
        MOV     AX, BXM
        MOV     AY, BYM
        MOV     AZ, ONEM
        MUL     AT, BXM, BYM
        CALL    selq
        CALL    padd
        MUL     AT, TE, TH      ; padd leaves E and H for T = E H
        SUB     CYMX, AY, AX
        ADD     CYPX, AY, AX
        MUL     CT2D, AT, D2M
        ADD     CZ2, AZ, AZ

; Rule 6: R' = [S]B + [k](-A), one pass over both scalars' bits from bit 255
; down: double, then add -A, B or B - A where k's bit, S's bit or both are
; set. 256 bits, whatever S and k are.
        LDW     AX, 0           ; the identity (0 : 1 : 1 : 0)
        MOV     AY, ONEM
        MOV     AZ, ONEM
        LDI     255
bit:    MUL     TA, AX, AX      ; dbl-2008-hwcd: A = X^2
        MUL     TB, AY, AY      ; B = Y^2
        MUL     TC, AZ, AZ
        ADD     TC, TC, TC      ; C = 2 Z^2
        ADD     TE, AX, AY
        MUL     TE, TE, TE
        SUB     TE, TE, TA
        SUB     TE, TE, TB      ; E = (X + Y)^2 - A - B
        SUB     TG, TB, TA      ; G = -A + B
        SUB     TF, TG, TC      ; F = G - C
        ADD     TH, TA, TB
        SUB     TH, ZERO, TH    ; H = -A - B
        MUL     AX, TE, TF      ; X = E F
        MUL     AY, TG, TH      ; Y = G H
        MUL     AZ, TF, TG      ; Z = F G (T = E H only if an addition follows)
        BTI     S
        JT      s_set
        BTI     K
        JF      next
        CALL    selq            ; k's bit: -A
        JMP     add
s_set:  BTI     K
        JT      both
        CALL    selb            ; S's bit: B
        JMP     add
both:   CALL    selc            ; both: B - A
add:    MUL     AT, TE, TH
        CALL    padd
next:   LOOPI   bit

; Encode R': x = X/Z and y = Y/Z, fully reduced, y with x's parity in bit 255;
; then compare all 32 bytes with R, the sign bit included.
        MOV     ZP, AZ
        CALL    pow250
        SETC    5
inv:    MUL     T0, T0, T0
        DJNZ    inv             ; Z^(2^255 - 32)
        MUL     ZI, T0, Z11     ; Z^(p - 2) = 1/Z
        MUL     XR, AX, ZI
        MUL     YR, AY, ZI
        MUL     XR, XR, ONE     ; out of Montgomery form
        MUL     YR, YR, ONE
        BT      XR, 0
        JF      encoded
        LDI     255
        BSI     YR
encoded:
        EQ      YR, R
        JF      mismatch
        VERD    0
        HALT
mismatch:
        VERD    2
        HALT
a_invalid:
        VERD    1
        HALT

; acc = acc + P (add-2008-hwcd-3, a = -1, k = 2d), P cached as
; (Y - X, Y + X, 2d T, 2 Z). Leaves E in TE and H in TH: T = E H is the
; caller's, only when an addition follows.
padd:   SUB     TA, AY, AX
        MUL     TA, TA, PYMX    ; A = (Y1 - X1)(Y2 - X2)
        ADD     TB, AY, AX
        MUL     TB, TB, PYPX    ; B = (Y1 + X1)(Y2 + X2)
        MUL     TC, AT, PT2D    ; C = T1 2d T2
        MUL     TD, AZ, PZ2     ; D = Z1 2 Z2
        SUB     TE, TB, TA      ; E = B - A
        SUB     TF, TD, TC      ; F = D - C
        ADD     TG, TD, TC      ; G = D + C
        ADD     TH, TB, TA      ; H = B + A
        MUL     AX, TE, TF
        MUL     AY, TG, TH
        MUL     AZ, TF, TG
        RET

selq:   MOV     PYMX, QYMX
        MOV     PYPX, QYPX
        MOV     PT2D, QT2D
        MOV     PZ2, QZ2
        RET
selb:   MOV     PYMX, BYMX
        MOV     PYPX, BYPX
        MOV     PT2D, BT2D
        MOV     PZ2, BZ2
        RET
selc:   MOV     PYMX, CYMX
        MOV     PYPX, CYPX
        MOV     PT2D, CT2D
        MOV     PZ2, CZ2
        RET

; T0 = z^(2^250 - 1) and Z11 = z^11 for z in ZP: ref10's chain (fe_pow22523,
; fe_invert), 249 squarings and 10 multiplications.
pow250: MUL     T0, ZP, ZP      ; z^2
        MUL     T1, T0, T0
        MUL     T1, T1, T1      ; z^8
        MUL     T1, ZP, T1      ; z^9
        MUL     Z11, T0, T1     ; z^11
        MUL     T0, Z11, Z11    ; z^22
        MUL     T0, T1, T0      ; z^(2^5 - 1)
        MUL     T1, T0, T0
        SETC    4
pw1:    MUL     T1, T1, T1
        DJNZ    pw1             ; z^(2^10 - 2^5)
        MUL     T0, T1, T0      ; z^(2^10 - 1)
        MUL     T1, T0, T0
        SETC    9
pw2:    MUL     T1, T1, T1
        DJNZ    pw2             ; z^(2^20 - 2^10)
        MUL     T1, T1, T0      ; z^(2^20 - 1)
        MUL     T2, T1, T1
        SETC    19
pw3:    MUL     T2, T2, T2
        DJNZ    pw3             ; z^(2^40 - 2^20)
        MUL     T1, T2, T1      ; z^(2^40 - 1)
        SETC    10
pw4:    MUL     T1, T1, T1
        DJNZ    pw4             ; z^(2^50 - 2^10)
        MUL     T0, T1, T0      ; z^(2^50 - 1)
        MUL     T1, T0, T0
        SETC    49
pw5:    MUL     T1, T1, T1
        DJNZ    pw5             ; z^(2^100 - 2^50)
        MUL     T1, T1, T0      ; z^(2^100 - 1)
        MUL     T2, T1, T1
        SETC    99
pw6:    MUL     T2, T2, T2
        DJNZ    pw6             ; z^(2^200 - 2^100)
        MUL     T1, T2, T1      ; z^(2^200 - 1)
        SETC    50
pw7:    MUL     T1, T1, T1
        DJNZ    pw7             ; z^(2^250 - 2^50)
        MUL     T0, T1, T0      ; z^(2^250 - 1)
        RET
