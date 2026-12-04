/* proof.c -- a GS/OS program the emulated IIgs runs at boot, in the Finder's
 * place (docs/RUNNING.md, Route 3; `just a2gs-proof`): the least that shows a
 * program of ours under GS/OS can use the console, read a file, find the
 * card and hash on it.
 *
 * GS/OS's class-1 calls only (<gsos.h>), no stdio. In order:
 *   1. open .CONSOLE, show the text screen, write "a2nix proof";
 *   2. read /System.Disk/Data/CARD.SLOT, one digit (nix/lib/mkA2gsDisk.nix);
 *   3. read the card's ID at $E0C0n1 (n = 8 + slot): "card in slot S" or,
 *      with no card, "no card in slot S" and on to 6;
 *   4. hash "abc" on the card -- HASH_INIT, HASH_PUSH, the bytes through
 *      DATA once READY, HASH_FINAL, P0 from PPORT (docs/CARD-ISA.md; the VM's
 *      card_hash in target/vm/c/card.c) -- and write P0's 64 hex digits;
 *   5. write "echo> ", read .CONSOLE up to a Return, write "got: " and it;
 *   6. write "bye" and QuitGS.
 *
 * The card's registers are reached by long addressing in bank $E0, where the
 * IIgs always maps I/O: a GS/OS program runs with its own data bank, so the
 * VM's absolute $C080,X would read its own memory. Every access is 8 bits
 * wide (SEP #$20): a 16-bit read of a port would take two bytes from it.
 */
#include <types.h>
#include <gsos.h>

#define REG_CMD     0
#define REG_CTRL    1
#define REG_DATA    4
#define REG_PSEL    6
#define REG_PPORT   7
#define CARD_ID     0xA2
#define V_HASH_INIT  0x10
#define V_HASH_FINAL 0x12
#define V_HASH_PUSH  0x15
#define ST_READY    0x10
#define ST_ERR      0x20
#define ST_DONE     0x40

static GSString255 path;
static Word con;                /* .CONSOLE's reference number */
static Word slot_x;             /* the card's slot times 16 */
static char line[256];

static Word len(const char *s)
{
    Word n = 0;
    while (s[n])
        n++;
    return n;
}

static GSString255Ptr gs(const char *s)
{
    Word i, n = len(s);
    for (i = 0; i < n; i++)
        path.text[i] = s[i];
    path.length = n;
    return &path;
}

static void write_n(const char *s, Word n)
{
    IORecGS io;
    io.pCount = 4;
    io.refNum = con;
    io.dataBuffer = (Pointer)s;
    io.requestCount = n;
    WriteGS(&io);
}

static void put(const char *s)
{
    write_n(s, len(s));
}

/* Super hi-res off ($C029 bit 7) and text on ($C051): the console driver
 * writes the text page but leaves the display as GS/OS's boot left it. */
static void text_screen(void)
{
    asm {
        sep #0x20
        lda >0xE0C029
        and #0x7F
        sta >0xE0C029
        sta >0xE0C051
        rep #0x20
    }
}

static Word cr8(Word reg)
{
    Word r = 0;
    asm {
        lda reg
        clc
        adc slot_x
        tax
        sep #0x20
        lda >0xE0C080,x
        sta r
        rep #0x20
    }
    return r;
}

static void cw8(Word reg, Word v)
{
    asm {
        lda reg
        clc
        adc slot_x
        tax
        sep #0x20
        lda v
        sta >0xE0C080,x
        rep #0x20
    }
}

/* SHA-256 of "abc" on the card into out; 0 if the card raised ERR. */
static int card_hash_abc(unsigned char *out)
{
    static const char msg[] = "abc";
    Word st, i;
    cw8(REG_CMD, V_HASH_INIT);
    cw8(REG_CMD, V_HASH_PUSH);
    do {
        st = cr8(REG_CMD);
        if (st & ST_ERR) {
            cw8(REG_CTRL, 0x01);
            return 0;
        }
    } while (!(st & ST_READY));
    for (i = 0; i < 3; i++)
        cw8(REG_DATA, (unsigned char)msg[i]);
    cw8(REG_CMD, V_HASH_FINAL);
    do
        st = cr8(REG_CMD);
    while (!(st & (ST_DONE | ST_ERR)));
    if (st & ST_ERR) {
        cw8(REG_CTRL, 0x01);
        return 0;
    }
    cw8(REG_PSEL, 0);
    for (i = 0; i < 32; i++)
        out[i] = (unsigned char)cr8(REG_PPORT);
    return 1;
}

/* The slot digit in CARD.SLOT, or 0. */
static Word read_slot(void)
{
    OpenRecGS op;
    IORecGS io;
    RefNumRecGS cl;
    char c = 0;
    op.pCount = 3;
    op.pathname = gs("/System.Disk/Data/CARD.SLOT");
    op.requestAccess = 1;
    OpenGS(&op);
    if (_toolErr)
        return 0;
    io.pCount = 4;
    io.refNum = op.refNum;
    io.dataBuffer = (Pointer)&c;
    io.requestCount = 1;
    ReadGS(&io);
    cl.pCount = 1;
    cl.refNum = op.refNum;
    CloseGS(&cl);
    return (c >= '1' && c <= '7') ? (Word)(c - '0') : 0;
}

/* A line from .CONSOLE, up to a Return. */
static Word read_line(void)
{
    IORecGS io;
    Word n = 0;
    char c;
    for (;;) {
        io.pCount = 4;
        io.refNum = con;
        io.dataBuffer = (Pointer)&c;
        io.requestCount = 1;
        ReadGS(&io);
        if (_toolErr || io.transferCount == 0)
            break;
        c &= 0x7F;
        if (c == '\r')
            break;
        if (n < sizeof line - 1)
            line[n++] = c;
    }
    line[n] = 0;
    return n;
}

static void quit(void)
{
    QuitRecGS q;
    q.pCount = 2;
    q.pathname = NULL;
    q.flags = 0;
    QuitGS(&q);
}

int main(void)
{
    static const char hex[] = "0123456789abcdef";
    OpenRecGS op;
    Word slot, i;
    unsigned char digest[32];
    char d[65], s[2];

    op.pCount = 3;
    op.pathname = gs(".CONSOLE");
    op.requestAccess = 3;
    OpenGS(&op);
    if (_toolErr) {
        quit();
        return 1;
    }
    con = op.refNum;
    text_screen();
    put("a2nix proof\r");

    slot = read_slot();
    if (slot == 0) {
        put("no CARD.SLOT\r");
    } else {
        slot_x = slot * 16;
        s[0] = (char)('0' + slot);
        s[1] = 0;
        if (cr8(REG_CTRL) != CARD_ID) {
            put("no card in slot ");
            put(s);
            put("\r");
        } else {
            put("card in slot ");
            put(s);
            put("\r");
            if (card_hash_abc(digest)) {
                for (i = 0; i < 32; i++) {
                    d[2 * i] = hex[digest[i] >> 4];
                    d[2 * i + 1] = hex[digest[i] & 15];
                }
                d[64] = 0;
                put(d);
                put("\r");
            } else {
                put("the card raised ERR\r");
            }
            put("echo> ");
            read_line();
            put("got: ");
            put(line);
            put("\r");
        }
    }
    put("bye\r");
    quit();
    return 0;
}
