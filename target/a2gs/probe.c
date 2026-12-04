/* probe.c -- what GS/OS 6.0.4 gives a program, for plan 2 (docs/EMULATOR.md,
 * "For plan 2"; `just a2gs-probe`). Launched at boot as Start, like proof.c,
 * it writes to .CONSOLE:
 *   - where the Loader put `big`, a 64 KB zero-filled array alone in its load
 *     segment (~ARRAYS), which the build marks bank-aligned (ALIGN and
 *     BANKSIZE $10000, scripts/omf-align.py): honoured if it starts a bank;
 *   - the largest block the Memory Manager grants in bank 0 (a binary search
 *     of NewHandle, fixed and locked, attrBank at $000000);
 *   - whether it grants a whole bank (64 KB that may not cross one);
 *   - MaxBlock, FreeMem and TotalMem.
 */
#pragma memorymodel 1

#include <types.h>
#include <gsos.h>
#include <memory.h>
#include <orca.h>

/* Alone in ~ARRAYS: ORCA/C puts every static array and struct there, so the
 * others here are locals or literals (a literal stays with its code). */
unsigned char big[0x10000UL];

static Word con;

static Word len(const char *s)
{
    Word n = 0;
    while (s[n])
        n++;
    return n;
}

static void put(const char *s)
{
    IORecGS io;
    io.pCount = 4;
    io.refNum = con;
    io.dataBuffer = (Pointer)s;
    io.requestCount = len(s);
    WriteGS(&io);
}

static void put_hex(LongWord v, Word digits)
{
    char b[9];
    Word i;
    for (i = 0; i < digits; i++)
        b[i] = "0123456789ABCDEF"[(v >> (4 * (digits - 1 - i))) & 15];
    b[digits] = 0;
    put("$");
    put(b);
}

static void put_dec(LongWord v)
{
    char b[11];
    Word i = 10;
    b[10] = 0;
    do {
        b[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    put(b + i);
}

/* The largest size, up to hi, that NewHandle grants with these attributes
 * at `where`: granting is monotone in the size, so a binary search. */
static LongWord largest(Word attr, Pointer where, LongWord hi)
{
    LongWord lo = 0, mid;
    Handle h;
    while (lo < hi) {
        mid = lo + (hi - lo + 1) / 2;
        h = NewHandle(mid, userid(), attr, where);
        if (_toolErr) {
            hi = mid - 1;
        } else {
            DisposeHandle(h);
            lo = mid;
        }
    }
    return lo;
}

int main(void)
{
    GSString255 path;
    OpenRecGS op;
    QuitRecGS q;
    Handle h;
    unsigned long a;

    path.length = 8;
    path.text[0] = '.'; path.text[1] = 'C'; path.text[2] = 'O'; path.text[3] = 'N';
    path.text[4] = 'S'; path.text[5] = 'O'; path.text[6] = 'L'; path.text[7] = 'E';
    op.pCount = 3;
    op.pathname = &path;
    op.requestAccess = 3;
    OpenGS(&op);
    if (!_toolErr) {
        con = op.refNum;
        asm {
            sep #0x20
            lda >0xE0C029
            and #0x7F
            sta >0xE0C029
            sta >0xE0C051
            rep #0x20
        }
        put("a2nix probe\r");

        a = (unsigned long)big;
        put("big at ");
        put_hex(a, 6);
        put((a & 0xFFFF) == 0 ? " bank-aligned\r" : " not bank-aligned\r");

        put("bank 0 largest block: ");
        put_dec(largest(attrLocked | attrFixed | attrBank | attrNoCross, (Pointer)0L, 0xFFFFUL));
        put(" bytes\r");

        h = NewHandle(0x10000UL, userid(), attrLocked | attrFixed | attrNoCross, (Pointer)0L);
        if (_toolErr) {
            put("whole bank: refused, error ");
            put_hex(_toolErr, 4);
            put("\r");
        } else {
            put("whole bank: at ");
            put_hex((LongWord)*h, 6);
            put("\r");
            DisposeHandle(h);
        }

        put("MaxBlock ");
        put_dec(MaxBlock());
        put(", FreeMem ");
        put_dec(FreeMem());
        put(", TotalMem ");
        put_dec(TotalMem());
        put("\rdone\r");
    }
    q.pCount = 2;
    q.pathname = NULL;
    q.flags = 0;
    QuitGS(&q);
    return 0;
}
