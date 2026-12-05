/* repl.c -- M3 (docs/COMPILER.md "Stage 4"): a prompt, a line typed on
 * standard input, compiled with no file -- no directory, no positions --
 * then run and printed by the VM, and the next, until the input ends.
 *
 * With no shell to give standard input and output -- GS/OS launching the VM
 * from a disk -- the console is `.CONSOLE` (memory.c con_open), where nobody
 * else echoes: the VM echoes each key, takes Delete or Ctrl-H back a
 * character (BS SP BS), and Ctrl-D on an empty line ends the input (plan 2,
 * Task 8). On standard input and output nothing changes.
 *
 * Each line is a run of its own (vm_once), the VM's state set up afresh.
 * What earlier lines left on the card is garbage, which the next mature
 * collection takes: nothing roots it. The window cache stays valid across
 * lines -- card memory is reused only by a compaction, which turns the ring
 * over itself -- but is dropped before each line all the same, so that each
 * starts with the whole ring. Without FRONT_REPL this is one run, as before.
 */
#pragma noroot
#pragma optimize 15

#include "vm.h"
#include "front.h"

segment "compile";

#define PROMPT      "nix> "
#define LINE_MAX    0xFF00U                 /* the source bank, under SRC_NAME */

struct gs_io  { uint16_t pcount, ref; void *buf; uint32_t req, got; };

static uint16_t rw(uint16_t num, uint16_t ref, void *buf, uint16_t n, uint32_t *got)
{
    struct gs_io io;
    uint16_t err;
    io.pcount = 4;
    io.ref = ref;
    io.buf = buf;
    io.req = n;
    io.got = 0;
    err = gsos_call(num, &io);
    *got = io.got;
    return err;
}

/* On .CONSOLE, the banner: what the REPL has to run in */
void console_init(void)
{
    con_open();
    if (!con_raw) return;
    say("a2nix REPL: ");
    say_dec((uint16_t)(*(volatile uint16_t *)HB_AT(HB_STACK_HI) - stack_floor + 1));
    say(" bytes of C stack\r");
}

void front_entry(void)
{
    uint8_t *src = (uint8_t *)SRC_BASE, c;
    uint16_t in, out, n;
    uint32_t got;
    int more = 1;
    if (*(volatile uint8_t *)FRONT_MODE_ADDR != FRONT_REPL) {
        vm_once();
        return;
    }
    console_init();
    in = con_in;
    out = con_out;
    *(uint8_t *)SRC_NAME = 0;                   /* a line has no file */
    while (more) {
        rw(0x2013, out, (void *)PROMPT, sizeof(PROMPT) - 1, &got);     /* Write */
        n = 0;
        for (;;) {                              /* Read, a byte at a time, to a CR or LF */
            if (rw(0x2012, in, &c, 1, &got) || got == 0) { more = 0; break; }
            if (con_raw) {                      /* .CONSOLE: each key as typed, high bit and all */
                c &= 0x7F;
                if (c == 0x04) {                /* Ctrl-D: the end, on an empty line */
                    if (n == 0) { rw(0x2013, out, (void *)"\r", 1, &got); more = 0; break; }
                    continue;
                }
                if (c == 0x7F || c == 0x08) {   /* Delete, Ctrl-H: a character back */
                    if (n) { --n; rw(0x2013, out, (void *)"\x08 \x08", 3, &got); }
                    continue;
                }
                if (c < 0x20 && c != 0x0D) {    /* the arrows, Esc, Ctrl-L: the driver's commands, */
                    if (c != 0x09) continue;    /* not the line's -- Down is a LF, not a Return */
                    c = ' ';                    /* Tab: a space */
                }
                rw(0x2013, out, (void *)&c, 1, &got);   /* the echo */
            }
            if (c == '\r' || c == '\n') break;
            if (n < LINE_MAX) src[n] = c;
            if (n <= LINE_MAX) ++n;             /* past it: too long, front_run says so */
        }
        if (n == 0) continue;                   /* an empty line, or the input's end */
        REPL_LEN = n;
        windows_turnover();
        vm_once();
    }
}
