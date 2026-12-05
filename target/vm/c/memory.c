/* memory.c -- the VM's memory, from the Memory Manager (plan 2; VM.md "Memory
 * map"), and its last word: a message, then Quit.
 *
 * The VM used to assume banks: the nursery in bank 1, the image in bank 3, and
 * so on. GS/OS gives an application what its Memory Manager grants, so at
 * start the VM asks it for each region -- 64 KB that may not cross a bank, so
 * bank-aligned -- and the regions' bases are globals from then on (vm.h). A
 * young pointer is $80bbxxxx with bb the nursery's bank, and the tests on a
 * pointer's tag read the tag from a global (young_hi, window_hi): `LDA abs`
 * where a constant was `LDA #`, two cycles a test. ORCA/C cannot make a
 * bank a relocated immediate (it computes `&x >> 16` with ~LSHR4), so a
 * Loader-placed segment would have needed the globals too (D34).
 *
 * Nothing here is cleared: GS/OS clears no memory it grants, and a2min fills
 * each grant with junk to hold the VM to that.
 */
#pragma noroot
#pragma optimize 15

#include "vm.h"
#include <memory.h>

segment "core";

uint16_t vm_uid;
uint32_t nursery_base, stage_base, image_base, window_base, scratch_base,
         src_base, front_base, front_out_base, fscratch_base;
uint16_t young_hi, window_hi, stage_hi;
void *rset_at;
uint16_t stack_floor, stack_min;

#define REGION(i) (((volatile uint32_t *)HB_AT(HB_REGION))[(uint16_t)(i)])

struct gs_std  { uint16_t pcount, prefix, ref; };
struct gs_io   { uint16_t pcount, ref; const void *buf; uint32_t req, got; };
struct gs_quit { uint16_t pcount; void *path; uint16_t flags; };
struct gs_open { uint16_t pcount, ref; const void *path; uint16_t access; };

/* The console (plan 2, Task 8): standard input and output, if a shell -- or
 * a2min -- gives them; else `.CONSOLE`, one ref both ways, as a program GS/OS
 * launched with no shell has it (GetStdRefNum: ref 0). Found on first use --
 * the first thing said, the first answer printed, the REPL's start -- so a
 * run that says nothing makes no GS/OS call (bench, to the cycle). */
uint16_t con_in, con_out;
uint8_t con_raw;

void con_open(void)
{
    struct gs_std d;
    struct gs_open o;
    if (con_out) return;
    d.pcount = 2;
    d.prefix = 10;
    d.ref = 0;
    gsos_call(0x2037, &d);                      /* GetStdRefNum: an error leaves ref 0 */
    con_in = d.ref;
    d.prefix = 11;
    d.ref = 0;
    gsos_call(0x2037, &d);
    con_out = d.ref;
    if (con_in && con_out) return;
    o.pcount = 3;
    o.ref = 0;
    o.path = "\x08\x00.CONSOLE";                /* a GS/OS string: its length a word */
    o.access = 3;                               /* read and write */
    if (gsos_call(0x2010, &o)) {                /* Open: nowhere left to say anything */
        con_in = con_out = 0;
        return;
    }
    con_in = con_out = o.ref;
    con_raw = 1;
    /* The console driver writes the text page and leaves the display as the
     * boot left it, super hi-res (EMULATOR.md): off ($C029 bit 7), text on
     * ($C051), 8 bits and long, whatever the data bank */
    asm {
        sep #0x20
        lda >0xE0C029
        and #0x7F
        sta >0xE0C029
        sta >0xE0C051
        rep #0x20
    }
}

/* A message to the console */
void say(const char *s)
{
    struct gs_io w;
    uint32_t n = 0;
    while (s[n]) ++n;
    con_open();
    w.pcount = 4;
    w.ref = con_out;
    w.buf = s;
    w.req = n;
    w.got = 0;
    gsos_call(0x2013, &w);                      /* Write */
}

/* Back to GS/OS: its Quit, to whatever launched the VM */
_Noreturn void vm_quit(void)
{
    struct gs_quit q;
    q.pcount = 2;
    q.path = 0;
    q.flags = 0;
    gsos_call(0x2029, &q);                      /* Quit: it does not return */
    for (;;) ;
}

/* v in decimal, by subtraction: a divide would link ~UDIV2 into bank 0, and
 * the powers of ten are a string literal, which stays with its code */
#define POW10 ((const uint16_t *)"\x10\x27\xE8\x03\x64\x00\x0A\x00\x01\x00")
void say_dec(uint16_t v)
{
    const uint16_t *pow10 = POW10;
    char b[6];
    uint16_t i, n = 0;
    uint8_t d;
    for (i = 0; i < 5; ++i) {
        for (d = 0; v >= pow10[i]; ++d) v -= pow10[i];
        if (d || n || i == 4) b[n++] = (char)('0' + d);
    }
    b[n] = 0;
    say(b);
}

static void say_hex(uint16_t v)
{
    char b[6];
    uint16_t i;
    b[0] = '$';
    for (i = 0; i < 4; ++i, v <<= 4)            /* constant shifts: no ~USHIFTRIGHT */
        b[1 + i] = "0123456789ABCDEF"[v >> 12];
    b[5] = 0;
    say(b);
}

/* Each region, a whole bank, in the order of HB_REGION's slots: nursery,
 * stage, image, windows (the remembered set at +$F000), scratch, source,
 * front, front_out, and the compiler's scratch. a2min stops at the WDM
 * after them, to put the run's input where the VM now says it lives. */
void regions_init(void)
{
    uint16_t i;
    Handle h;
    char nth[4];

    vm_uid = MMStartUp();
    for (i = 0; i < REGIONS_N; ++i) {
        h = NewHandle(0x10000UL, vm_uid, attrLocked | attrFixed | attrNoCross | attrNoSpec, 0L);
        if (_toolErr) {
            nth[0] = (char)('1' + i);
            nth[1] = i == 0 ? 's' : i == 1 ? 'n' : i == 2 ? 'r' : 't';
            nth[2] = i == 0 ? 't' : i < 3 ? 'd' : 'h';
            nth[3] = 0;
            say("a2nix: the VM needs 9 banks of 64 KB, and the Memory Manager refused the ");
            say(nth);
            say(" (error ");
            say_hex(_toolErr);
            say(")\r");
            vm_quit();
        }
        REGION(i) = (uint32_t)*h;
    }
    nursery_base   = REGION(0);
    stage_base     = REGION(1);
    image_base     = REGION(2);
    window_base    = REGION(3);
    scratch_base   = REGION(4);
    src_base       = REGION(5);
    front_base     = REGION(6);
    front_out_base = REGION(7);
    fscratch_base  = REGION(8);
    young_hi  = (uint16_t)(0x8000U | BYTE_OF(nursery_base, 2));
    window_hi = (uint16_t)(0x8000U | BYTE_OF(window_base, 2));
    stage_hi  = (uint16_t)(0x8000U | BYTE_OF(stage_base, 2));
    rset_at   = (void *)(YOUNG_TAG | RSET_BASE);
    asm {
        wdm 0xA2
    }
}

/* The C stack: the largest block bank 0 has, up to STACK_WANT, by a binary
 * search of NewHandle in 64-byte steps -- fixed, locked, page-aligned, in
 * bank 0 -- and at least STACK_LEAST. The block goes in the harness block
 * (HB_STACK_LO/HI, where a2min's tripwire reads it); its top is returned
 * for vm_entry to move S to. The Memory Manager need not give the stack the
 * last of bank 0: what the VM's other users need comes from other banks. */
uint16_t stack_init(void)
{
    uint16_t lo = 0, hi = STACK_WANT / 64 + 1, mid, n;
    Handle h;
    while (hi - lo > 1) {
        mid = (uint16_t)((lo + hi) >> 1);
        h = NewHandle((uint32_t)mid * 64, vm_uid,
                      attrBank | attrFixed | attrLocked | attrNoCross | attrPage, 0L);
        if (_toolErr) hi = mid;
        else { DisposeHandle(h); lo = mid; }
    }
    n = (uint16_t)(lo * 64);
    if (n < STACK_LEAST) {
        say("a2nix: the C stack needs 8192 bytes of bank 0, and ");
        say_dec(n);
        say(" are free\r");
        vm_quit();
    }
    h = NewHandle(n, vm_uid, attrBank | attrFixed | attrLocked | attrNoCross | attrPage, 0L);
    if (_toolErr) vm_quit();                    /* granted a moment ago: never */
    stack_floor = (uint16_t)(uint32_t)*h;
    stack_min = (uint16_t)(stack_floor + STACK_MARGIN);
    *(volatile uint16_t *)HB_AT(HB_STACK_LO) = stack_floor;
    *(volatile uint16_t *)HB_AT(HB_STACK_HI) = (uint16_t)(stack_floor + n - 1);
    return (uint16_t)(stack_floor + n - 1);
}
