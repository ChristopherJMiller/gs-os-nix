/* mmfault.c -- a write into a block the program has given back (plan 2; the
 * cases `mm-fault` and `app-fault` of scripts/a2min-gs.sh). a2min must stop
 * it: nobody owns that memory. On a IIgs it would land on whatever the Memory
 * Manager gave out next. The block is a page of its own (attrPage, 256 bytes):
 * the tripwire is kept by page, and launched (--run-app) the block would
 * otherwise share its page with the program's code, still owned. */
#pragma noroot
#pragma optimize 15

#include <stdint.h>
#include <memory.h>

void mf_entry(void);
static uint16_t gs_call(uint16_t num, void *pb);

void mf_entry(void)
{
    struct { uint16_t pcount; void *path; uint16_t flags; } q;
    uint16_t uid;
    Handle h;
    uint8_t *p;

    asm {
        phk
        plb
    }
    uid = MMStartUp();
    h = NewHandle(0x100UL, uid, attrLocked | attrFixed | attrPage, 0L);
    p = (uint8_t *)*h;
    DisposeHandle(h);
    p[0x10] = 1;                            /* nobody's now */
    q.pcount = 2;
    q.path = 0;
    q.flags = 0;
    gs_call(0x2029, &q);                    /* Quit */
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
