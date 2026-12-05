/* launch.c -- `Start` on the REPL's boot disk (.#a2gs-disk-repl; plan 2,
 * Task 9): GS/OS runs it after boot, in the Finder's place, and it hands the
 * machine to the VM on its own volume, in the second drive: QuitGS to
 * /A2NIX/CVM, which GS/OS loads and launches as it would any application.
 * The release's System.Disk keeps everything else; the VM, 520 blocks, does
 * not fit beside it (EMULATOR.md "For plan 2").
 *
 * If the VM is not there -- no volume in the second drive, no file -- it
 * says so on .CONSOLE, with the text screen on, waits for a key, and quits.
 * It asks GetFileInfo first: a QuitGS to a pathname never fails to its
 * caller. With no volume GS/OS asks for the disk ("Please insert the disk:
 * A2NIX"), and with no file it says "system error $0046 occurred while
 * trying to run the next application" and offers to return to the
 * launching application -- this one, which would quit to it again
 * (measured on the emulated IIgs, plan 2, Task 9).
 * GS/OS's class-1 calls only (<gsos.h>), no stdio, as proof.c.
 */
#include <types.h>
#include <gsos.h>

#define VM_PATH "/A2NIX/CVM"

static GSString255 path;
static Word con;

static GSString255Ptr gs(const char *s)
{
    Word n = 0;
    while (s[n]) {
        path.text[n] = s[n];
        n++;
    }
    path.length = n;
    return &path;
}

static void put(const char *s)
{
    IORecGS io;
    Word n = 0;
    while (s[n])
        n++;
    io.pCount = 4;
    io.refNum = con;
    io.dataBuffer = (Pointer)s;
    io.requestCount = n;
    WriteGS(&io);
}

/* Super hi-res off ($C029 bit 7) and text on ($C051), as proof.c: the
 * console driver writes the text page and leaves the display as the boot
 * left it. */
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

int main(void)
{
    static const char hex[] = "0123456789ABCDEF";
    QuitRecGS q;
    FileInfoRecGS fi;
    OpenRecGS op;
    IORecGS io;
    Word err, i;
    char e[6], c;

    fi.pCount = 3;                      /* is it there: access, then its file type */
    fi.pathname = gs(VM_PATH);
    GetFileInfoGS(&fi);
    err = _toolErr;
    q.pCount = 2;
    q.flags = 0;
    if (!err) {
        q.pathname = gs(VM_PATH);
        QuitGS(&q);                     /* does not return: GS/OS has it now */
        err = _toolErr;
    }

    op.pCount = 3;
    op.pathname = gs(".CONSOLE");
    op.requestAccess = 3;
    OpenGS(&op);
    if (!_toolErr) {
        con = op.refNum;
        text_screen();
        e[0] = '$';
        for (i = 0; i < 4; i++)
            e[1 + i] = hex[(err >> (12 - 4 * i)) & 15];
        e[5] = 0;
        put("a2nix: cannot launch " VM_PATH ": error ");
        put(e);
        put("\r");
        io.pCount = 4;                  /* a key, so the message can be read */
        io.refNum = con;
        io.dataBuffer = (Pointer)&c;
        io.requestCount = 1;
        ReadGS(&io);
    }
    q.pathname = NULL;
    QuitGS(&q);
    return 1;
}
