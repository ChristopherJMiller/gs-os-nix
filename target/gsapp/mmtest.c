/* mmtest.c -- the Memory Manager and the launch, as the VM uses them (plan 2,
 * docs/superpowers/plans/2026-12-04-emulated-iigs-2-vm-as-gsos-app.md; the
 * cases `mm` and `app` of scripts/a2min-gs.sh). Built as the VM is: no
 * ORCALib start-up, its own entry, which sets the data bank before it reads a
 * global, then MMStartUp for its user ID. It writes four lines to standard
 * output and quits through GS/OS:
 *   mm: data bank $00       the data bank it was entered with: GS/OS's launch
 *                           promises none of the program's own, and a2min's
 *                           is $00 (the case `app`), so a program that forgot
 *                           to set it would write its globals into bank 0
 *   mm: user id ok          MMStartUp gave a non-zero ID
 *   mm: bank at $XX0000     a 64 KB block that may not cross a bank, its first
 *                           and last bytes written and read back
 *   mm: bank 0 largest N    the largest fixed block in bank 0 (a binary search)
 *   mm: done
 */
#pragma noroot
#pragma optimize 15

#include <stdint.h>
#include <memory.h>

static uint16_t uid, out;

void mm_entry(void);
static uint16_t gs_call(uint16_t num, void *pb);
static void put(const char *s);
static void put_hex(uint32_t v, uint16_t digits);
static void put_dec(uint32_t v);
static uint32_t largest_bank0(void);
static void quit(void);

/* FIRST: the load file's entry point. The data bank is whatever the launcher
 * left -- GS/OS promises nothing -- so it is set before any global is read. */
void mm_entry(void)
{
    struct { uint16_t pcount, prefix, ref; } s;
    Handle h;
    uint8_t *p;
    uint32_t a;
    uint16_t dbr0 = 0;

    asm {
        sep #0x20
        phb
        pla
        sta dbr0
        rep #0x20
        phk
        plb
    }
    uid = MMStartUp();
    s.pcount = 2;
    s.prefix = 11;
    s.ref = 0;
    gs_call(0x2037, &s);                    /* GetStdRefNum: standard output */
    out = s.ref;

    put("mm: data bank ");
    put_hex(dbr0, 2);
    put("\r");
    put(uid && !_toolErr ? "mm: user id ok\r" : "mm: no user id\r");

    h = NewHandle(0x10000UL, uid, attrLocked | attrFixed | attrNoCross | attrNoSpec, 0L);
    if (_toolErr) {
        put("mm: bank refused, error ");
        put_hex(_toolErr, 4);
        put("\r");
    } else {
        p = (uint8_t *)*h;
        a = (uint32_t)p;
        p[0] = 0x5A;
        p[0xFFFFUL] = 0xA5;
        put(p[0] == 0x5A && p[0xFFFFUL] == 0xA5 && (a & 0xFFFFUL) == 0 ? "mm: bank at " : "mm: bad bank at ");
        put_hex(a, 6);
        put("\r");
        DisposeHandle(h);
    }

    put("mm: bank 0 largest ");
    put_dec(largest_bank0());
    put("\rmm: done\r");
    quit();
}

/* GS/OS's stack entry, as the VM's gsos.c */
static uint16_t gs_call(uint16_t num, void *pb)
{
    uint16_t err;
    asm {
        lda pb+2
        pha
        lda pb
        pha
        lda num
        pha
        jsl 0xE100B0
        sta err
    }
    return err;
}

static void put(const char *s)
{
    struct { uint16_t pcount, ref; const char *buf; uint32_t req, got; } w;
    uint32_t n = 0;
    while (s[n])
        n++;
    w.pcount = 4;
    w.ref = out;
    w.buf = s;
    w.req = n;
    w.got = 0;
    gs_call(0x2013, &w);                    /* Write */
}

static void put_hex(uint32_t v, uint16_t digits)
{
    char b[9];
    uint16_t i;
    for (i = 0; i < digits; i++)
        b[i] = "0123456789ABCDEF"[(uint16_t)(v >> (4 * (digits - 1 - i))) & 15];
    b[digits] = 0;
    put("$");
    put(b);
}

static void put_dec(uint32_t v)
{
    char b[11];
    uint16_t i = 10;
    b[10] = 0;
    do {
        b[--i] = (char)('0' + (uint16_t)(v % 10));
        v /= 10;
    } while (v);
    put(b + i);
}

/* The largest size NewHandle grants in bank 0: granting is monotone in the
 * size, so a binary search, each grant given back */
static uint32_t largest_bank0(void)
{
    uint32_t lo = 0, hi = 0xFFFFUL, mid;
    Handle h;
    while (lo < hi) {
        mid = lo + (hi - lo + 1) / 2;
        h = NewHandle(mid, uid, attrLocked | attrFixed | attrBank | attrNoCross, 0L);
        if (_toolErr) {
            hi = mid - 1;
        } else {
            DisposeHandle(h);
            lo = mid;
        }
    }
    return lo;
}

static void quit(void)
{
    struct { uint16_t pcount; void *path; uint16_t flags; } q;
    q.pcount = 2;
    q.path = 0;
    q.flags = 0;
    gs_call(0x2029, &q);                    /* Quit: it does not return */
}
