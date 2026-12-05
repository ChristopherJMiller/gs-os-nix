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

#define REGION(i) (((volatile uint32_t *)HB_AT(HB_REGION))[(uint16_t)(i)])

struct gs_std  { uint16_t pcount, prefix, ref; };
struct gs_io   { uint16_t pcount, ref; const void *buf; uint32_t req, got; };
struct gs_quit { uint16_t pcount; void *path; uint16_t flags; };

/* A message to standard output (plan 2, Task 8: or the console) */
void say(const char *s)
{
    struct gs_std d;
    struct gs_io w;
    uint32_t n = 0;
    while (s[n]) ++n;
    d.pcount = 2;
    d.prefix = 11;
    d.ref = 0;
    gsos_call(0x2037, &d);                      /* GetStdRefNum */
    w.pcount = 4;
    w.ref = d.ref;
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
