// a2min -- a minimal 65816 machine wired directly to the Verilated a2nix card.
//
// WHY THIS EXISTS
// ---------------
// M2 is a claim about the CARD: that real 65816 machine code, executing real bus
// cycles, drives the real RTL to a store path identical to upstream nix. It is not a
// claim about Apple's firmware.
//
// MAME can only start apple2gs if it has all four ROMs, and one of them
// (344s0047.bin, region "gfx1") is the character-generator font -- irrelevant to a
// headless run that reads its answer out of memory, but still mandatory. Those ROMs
// are copyrighted and not redistributable, so a MAME-only M2 could never run in CI.
//
// So this harness supplies the smallest thing that can execute the real binary: RAM,
// a slot decoder, and a 65816 interpreter. No ROM, no OS, no copyrighted material --
// and it runs the *same* .bin and the *same* RTL.
//
// This is a TEST HARNESS, not an emulator. It is not an Apple IIgs and does not
// pretend to be: no video, no ROM, no soft switches, no interrupts. MAME remains the
// higher-fidelity confirmation for when a full romset is available (real slot timing,
// real GS/OS, the genuine FPI clock stretch).
//
// NATIVE MODE
// -----------
// Both modes are modelled. Emulation mode (E=1) is the 6502-compatible 8-bit machine
// the early demos use. Native mode (E=0) is what the L4 bytecode VM needs: the M and
// X flags select 16-bit accumulator and index widths, the stack pointer and direct
// page register are 16 bits, and the data/program bank registers give a 24-bit
// address space with the long addressing modes. A 64-bit-int lazy evaluator in 8-bit
// mode would be a dishonest baseline; the 16-bit registers are the reason to be on a
// 65816 at all.
//
// Unknown opcodes ABORT rather than being skipped. A silently-ignored instruction
// would produce a wrong digest that still looks like a hash, which is the failure
// mode this whole project is most careful about. Decimal mode aborts for the same
// reason, and so does anything interrupt-related: none of that is modelled, and a
// program that reaches it is outside what this harness can vouch for.
//
// CYCLE COUNTS are the WDC data-sheet base costs: 2 per instruction, plus the
// addressing-mode cost, plus one per extra byte moved when a register is 16 bits
// wide, plus one for direct-page modes when the D register's low byte is non-zero.
// Not modelled: the page-crossing penalty on indexed reads, and the 6502
// direct-page wrap in emulation mode. They exist so the CARD:CPU ratio -- which is
// what the verb-economics gate measures -- is right to within a few percent, not so
// that the harness could pass as a cycle-exact emulator.

#include "Va2nix_card.h"
#include "Va2nix_card___024root.h"   // the model's whole state, for the quiet-clock test
#include "verilated.h"

#include "cardbus.h"      // tag constants, for verifying the promoted graph
#include "heapmem.h"
#include "cpu65816.h"
#include "gsos_fs.h"     // A2MIN_MOUNT: GS/OS's file calls, read-only (docs/GSOS.md)
#include "gsos_mem.h"    // the Memory Manager, orcarun's (plan 2)
#include "omf_load.h"    // the Loader, orcarun's (plan 2)

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

// --- Timing ---------------------------------------------------------------------
// The card runs on its own 50 MHz oscillator; the IIgs CPU runs at 2.8 MHz, and any
// $Cxxx access is stretched to 1.024 MHz by the FPI. So:
constexpr int CARD_CYCLES_PER_CPU_CYCLE = 18;  // 50 MHz / 2.8 MHz
constexpr int CARD_CYCLES_PER_SLOT_ACCESS = 48; // 50 MHz / 1.024 MHz

constexpr uint32_t RAM_BYTES   = 0x1000000;     // 16 MB: the 65816's whole address space
constexpr uint16_t LOAD_ADDR   = 0x2000;
constexpr uint16_t HALT_ADDR   = 0xFFFE;        // RTS from the entry point lands here
constexpr uint16_t RESULT      = 0x0300;        // the other programs' answer (--run-bin, the self-test, the benches)
constexpr uint16_t RESULT_STAT = 0x0320;
constexpr uint16_t SELFTEST_RESULT = 0x0400;    // the native self-test's word table
constexpr size_t   NBC_MAX     = 0xFFF0;
// The VM's harness block (target/vm/c/vm.h struct harness): 256 bytes of its
// own globals, at the offsets page 3 had until plan 2, found once a run by its
// signature. Page 3 is GS/OS's on the IIgs; nothing a VM run does writes it.
uint32_t hb_base = 0;
constexpr uint32_t HB_RESULT = 0x00, HB_DIAG = 0x10, HB_STAT = 0x20,      // RESULT, DIAG (main.c diag_write), STAT
                   HB_GC_STRESS = 0x30, HB_VERB_MASK = 0x31, HB_RSET_LIMIT = 0x32, HB_RESERVE_STRESS = 0x33,
                   HB_GSOS = 0x34, HB_MATURE_STRESS = 0x35, HB_FRONT_MODE = 0x36, HB_PRINT = 0x37,
                   HB_SRC_LEN = 0x38, HB_SIG_TRACE = 0x3A, HB_FLAGS_END = 0x3B, HB_STATS = 0x40, HB_SIG = 0xE0;
constexpr char HB_SIGNATURE[] = "A2NIXHB1";
constexpr uint32_t HB_REGION = 0x70, HB_STACK_LO = 0xB0, HB_STACK_HI = 0xB2;

// The card's slot, set to Your Card in the Control Panel (and $C02D); every
// other slot is set to its built-in port. A2MIN_NO_CARD=1 leaves the slot set
// to Your Card and empty: its registers read $00, so the VM finds no card.
int card_slot = 4;
bool card_absent = false;
// A2MIN_FLOAT_SLOT=n: slot n set to Your Card too, and empty. On the IIgs an
// empty slot's registers read the floating bus -- the byte the video scanner
// is fetching -- and a '"' on the text screen is $A2, the card's ID: here every
// read is $A2, the worst case; writes go nowhere. The VM must not take it for
// the card (card.c card_find; docs/EMULATOR.md, 2026-12-05).
int float_slot = 0;
// Armed for the VM's runs (Task 5): a read or write of a slot's registers
// that is not set to Your Card ends the run -- on the IIgs it is the built-in
// port's (slot 6's disk, slot 7's AppleTalk), never the card's. Off for the
// bare-metal demos (storepath_demo, nursery_bench), which scan slots 7-1.
bool your_card_only = false;
// A2MIN_CARD_REFUSE=<verb>: the card answers that verb E_BADVERB, as a card
// built before it would -- a2min hands it $FF, a verb no card has, instead.
int refuse_verb = -1;
// COMPACTs the CPU has issued: one a mature collection, counted on the bus
// because --repl's VM clears its own counters every line
unsigned compacts = 0;
// Every verb written to CMD, by opcode, and the order each was first written:
// the card's work, which `just a2gs-repl` holds MAME's to line by line
// (docs/superpowers/plans/2026-12-05-card-on-mame.md). Counted as written,
// before A2MIN_CARD_REFUSE's substitution.
uint32_t verb_count[256] = {};
std::vector<uint8_t> verb_order;

// CARD-ISA.md's names for the verbs the VM writes; any other prints as $xx
static std::string verb_name(uint8_t v) {
    switch (v) {
    case 0x10: return "HASH_INIT";  case 0x11: return "HASH_STREAM"; case 0x12: return "HASH_FINAL";
    case 0x15: return "HASH_PUSH";  case 0x25: return "RESERVE";     case 0x26: return "GEOMETRY";
    case 0x30: return "LOOKUP";     case 0x40: return "MARK";        case 0x41: return "COMPACT";
    case 0x50: return "ALU64";
    }
    char b[4];
    std::snprintf(b, sizeof b, "$%02X", v);
    return b;
}

// `verbs: HASH_INIT 1, HASH_PUSH 3, HASH_FINAL 1` in order of first use, or `verbs: none`
static void print_verbs() {
    std::printf("verbs:");
    if (verb_order.empty()) std::printf(" none");
    for (size_t i = 0; i < verb_order.size(); ++i)
        std::printf("%s %s %u", i ? "," : "", verb_name(verb_order[i]).c_str(), verb_count[verb_order[i]]);
    std::printf("\n");
}

Va2nix_card *card = nullptr;
HeapMem<Va2nix_card> heap;          // the card's off-chip heap, distinct from CPU RAM
std::vector<uint8_t> ram(RAM_BYTES);// the 65816's own address space

uint64_t card_cycles = 0;
uint64_t slot_accesses = 0;


// See the port contract in sim/heapmem.h for why settle/commit straddle the edge.
void tick() {
    heap.settle(card);
    card->clk = 0;
    card->eval();
    card->clk = 1;
    card->eval();
    heap.commit(card);
    ++card_cycles;
}

// The card is clocked only while clocking it can change something.
//
// Measured (perf, 2026-09-24): with the card clocked 18 times per CPU cycle,
// ~all of a2min's time was the Verilated model -- 0.4M simulated cycles per
// second, 7x slower than the machine it models -- while the card sat idle
// between verbs almost all the time. So: a Verilated model is deterministic,
// and if one full tick leaves every byte of its state unchanged and writes
// nothing to the heap, every later tick with the same inputs does the same.
// From then until an input changes (card_read, card_write, bring_up_card
// clear the flag) the ticks are counted, not simulated. That is exact by
// construction -- it needs no knowledge of which engines the RTL has or when
// each is idle -- and A2MIN_EXACT_CLOCK=1 turns it off, so any output can be
// compared with and without.
bool card_quiet = false;
bool exact_clock = false;
std::vector<uint8_t> card_snap;

void advance(int n) {
    const std::size_t sz = sizeof(*card->rootp);
    const auto *state = reinterpret_cast<const uint8_t *>(card->rootp);
    while (n > 0) {
        if (card_quiet && !exact_clock) { card_cycles += static_cast<uint64_t>(n); return; }
        if (card_snap.size() != sz) card_snap.resize(sz);
        std::memcpy(card_snap.data(), state, sz);
        tick();
        --n;
        card_quiet = !card->mem_we && std::memcmp(card_snap.data(), state, sz) == 0;
    }
}

[[noreturn]] void die(const char *what, uint32_t where) {
    std::fprintf(stderr, "a2min: %s at $%06X\n", what, where);
    std::exit(3);
}

// --- The Memory Manager (sim/gsos_mem.h, orcarun's own) -------------------------
// What GS/OS gives an application on an 8 MB IIgs, as plan 2's VM asks for it:
// bank 0 from $0800 to $BFFF less what is loaded there, and banks $02-$7F.
// Bank 1 is kept out, as the IIgs keeps it (it shadows the screens); banks
// $E0-$E1 are the system's, and $E0 holds the handle records -- under
// its I/O page at $E0C000.
// A2MIN_RAM_BANKS=n ends the pool at bank n + 1: a smaller machine.
constexpr uint32_t MM_BANK0_LO = 0x000800, MM_BANK0_HI = 0x00C000;
constexpr uint32_t MM_GEN_LO = 0x020000, MM_GEN_HI = 0x800000;
constexpr uint32_t MM_HANDLES = 0xE00000, MM_HANDLES_END = 0xE0C000;
constexpr uint16_t APP_UID = 0x1002;      // the application's user ID, as orcarun's
constexpr uint16_t SYS_UID = 0x3001;      // GS/OS's own: what it holds of bank 0 (A2MIN_BANK0_FREE)
// The C VM's stack sizes (target/vm/c/vm.h; scripts/bank-gate.py holds them
// equal): the largest bank-0 block up to WANT, at least LEAST, S checked
// against its floor + MARGIN. The tripwire below is the C stack's.
constexpr uint16_t VM_STACK_WANT = 0x5000, VM_STACK_LEAST = 0x2000, VM_STACK_MARGIN = 0x0400;
// omf2bin's stub starts S at $BFFF: the entry stack, 1 KB, the program's
// until the VM moves to its own
constexpr uint32_t ENTRY_STACK_LO = 0xBC00;
// A2MIN_BANK0_FREE=n: bank 0 as GS/OS leaves it, one free run of n bytes
// (page-aligned down) just after the program, the rest GS/OS's; by default
// the VM's whole stack. A2MIN_STACK_ROOM=n: when S first moves into the VM's
// block, a2min lowers it to leave n bytes over the floor -- what the stub's
// LDA #top was patched for before plan 2: scripts/stack-stress.sh steps it.
uint32_t bank0_free = VM_STACK_WANT;
bool bank0_free_set = false;
uint32_t stack_room = 0;
void mm_fatal(const char *msg, uint32_t v) {
    std::fprintf(stderr, "a2min: Memory Manager: ");
    std::fprintf(stderr, msg, static_cast<unsigned>(v));
    std::fprintf(stderr, "\n");
    std::exit(3);
}
gsmem::MemMgr mm(ram, gsmem::Pool{MM_BANK0_LO, MM_BANK0_HI, MM_GEN_LO, MM_GEN_HI, MM_HANDLES, MM_HANDLES_END}, mm_fatal);

// The ownership tripwire (A2MIN_OWN=1; plan 2): a write is allowed only to
// memory someone owns -- the loaded program, its entry stack, page 1, or a
// block the Memory Manager granted and has not had back. Anything else is a
// region used before it was asked for, or after it was given back: on a IIgs,
// someone else's memory. Kept by 256-byte page, so a block's slack in its last
// page is not caught; armed at the program's entry, so the launcher's own
// writes are not the program's.
bool own_on = false, own_armed = false;
uint32_t own_entry = 0;                   // where the program starts: the tripwire arms there
std::vector<uint16_t> own_pages(RAM_BYTES >> 8);
void own_change(const gsmem::Block &b, bool granted) {
    if (!b.size || b.uid != APP_UID) return;     // GS/OS's blocks are not the program's
    for (uint32_t pg = b.addr >> 8; pg <= (b.addr + b.size - 1) >> 8; ++pg)
        own_pages[pg] = static_cast<uint16_t>(own_pages[pg] + (granted ? 1 : -1));
}
[[noreturn]] void own_fault(uint32_t a);

// --- Slot I/O ---------------------------------------------------------------------
// The I/O page is in banks $00, $01, $E0 and $E1: the VM reaches the card at
// $E0C0nX, by long address, whatever its data bank (Task 5).
bool io_bank(uint32_t a) { const uint32_t b = a >> 16; return b == 0x00 || b == 0x01 || b == 0xE0 || b == 0xE1; }
bool is_slot_io(uint32_t a) { return io_bank(a) && (a & 0xFFFF) >= 0xC080 && (a & 0xFFFF) <= 0xC0FF; }
bool is_slot_reg(uint32_t a) { return io_bank(a) && (a & 0xFFFF) == 0xC02D; }
// The display's soft switches, which the VM sets on .CONSOLE (plan 2, Task 8):
// NEWVIDEO ($C029; GS/OS's boot leaves super hi-res on, $C1) and TXTSET
// ($C051). Any other write to the I/O page is to memory nobody owns.
uint8_t newvideo = 0xC1;
bool txtset = false;
bool is_display(uint32_t a) { return io_bank(a) && ((a & 0xFFFF) == 0xC029 || (a & 0xFFFF) == 0xC051); }
int  slot_of(uint32_t a) { return static_cast<int>((a & 0xF0) >> 4) - 8; }
[[noreturn]] void not_your_card(const char *how, uint32_t a);

// A2MIN_BUSLOG=1: which card addresses the CPU reads through the DATA port,
// how often, and how many bytes -- watched from the bus, so it needs nothing
// from the program. The VM's counters say "4,950 window copies moving 238 KB";
// this says which objects they were, which is what decides whether the fix is
// a bigger window cache, a smarter one, or reading less. A burst starts at the
// first DATA read after A0 is set and runs until A0 is set again.
bool buslog_on = false;
uint8_t bl_sel = 0, bl_idx = 0;
uint32_t bl_a0 = 0, bl_start = 0;
bool bl_fresh = false;
std::map<uint32_t, std::pair<std::uint64_t, std::uint64_t>> bl_reads;   // start -> (bursts, bytes)

void buslog_write(uint8_t off, uint8_t v) {
    if (off == 2) { bl_sel = v; bl_idx = 0; }                        // ASEL rewinds the port index
    else if (off == 3 && bl_sel == 0 && bl_idx < 4) {                // APORT, A0
        bl_a0 = (bl_a0 & ~(0xFFu << (8 * bl_idx))) | (static_cast<uint32_t>(v) << (8 * bl_idx));
        if (++bl_idx == 4) bl_fresh = true;
    }
}
void buslog_read(uint8_t off) {
    if (off != 4) return;                                            // DATA
    if (bl_fresh) { bl_start = bl_a0; bl_fresh = false; ++bl_reads[bl_start].first; }
    ++bl_reads[bl_start].second;
}

uint8_t card_read(uint8_t off) {
    if (buslog_on) buslog_read(off);
    card->c0n_addr  = off;
    card->c0n_read  = 1;
    card->c0n_write = 0;
    card->eval();
    const uint8_t v = card->c0n_rdata;
    tick();                               // commit the auto-increment
    card->c0n_read = 0;
    card_quiet = false;                   // an input changed
    advance(CARD_CYCLES_PER_SLOT_ACCESS - 1);
    ++slot_accesses;
    return v;
}

void card_write(uint8_t off, uint8_t v) {
    if (buslog_on) buslog_write(off, v);
    if (off == R_CMD && verb_count[v]++ == 0) verb_order.push_back(v);
    if (off == R_CMD && v == refuse_verb) v = 0xFF;
    if (off == R_CMD && v == V_COMPACT) ++compacts;
    card->c0n_addr  = off;
    card->c0n_wdata = v;
    card->c0n_write = 1;
    card->c0n_read  = 0;
    tick();
    card->c0n_write = 0;
    card_quiet = false;                   // an input changed
    advance(CARD_CYCLES_PER_SLOT_ACCESS - 1);
    ++slot_accesses;
}

// The C-stack tripwire (run_to_halt, below)
extern uint16_t sp_floor;
extern uint32_t bank0_end;
extern bool sp_armed;
[[noreturn]] void stack_overflow(const char *how, uint32_t a);
[[noreturn]] void page3_write(uint32_t a);

// --- 24-bit memory ---------------------------------------------------------------
uint8_t rd8(uint32_t a) {
    a &= 0xFFFFFF;
    if (is_slot_io(a)) {
        if (slot_of(a) == card_slot) return card_absent ? 0x00 : card_read(a & 0x0F);
        if (float_slot && slot_of(a) == float_slot) return 0xA2;
        if (your_card_only) not_your_card("a read of", a);
        return 0x00;                      // empty slot: the scan must see nothing
    }
    if (is_slot_reg(a))
        return static_cast<uint8_t>((card_slot > 0 ? 1u << card_slot : 0) | (float_slot > 0 ? 1u << float_slot : 0));
    if (io_bank(a) && (a & 0xFFFF) == 0xC029) return newvideo;
    if (a >= RAM_BYTES) die("read outside modelled RAM", a);
    return ram[a];
}

void wr8(uint32_t a, uint8_t v) {
    a &= 0xFFFFFF;
    if (is_slot_io(a)) {
        if (slot_of(a) == card_slot) { if (!card_absent) card_write(a & 0x0F, v); }
        else if (float_slot && slot_of(a) == float_slot) {}
        else if (your_card_only) not_your_card("a write to", a);
        return;
    }
    if (is_slot_reg(a)) die("a write to the slot register $C02D", a);
    if (is_display(a)) { if ((a & 0xFFFF) == 0xC029) newvideo = v; else txtset = true; return; }
    if (a >= RAM_BYTES) die("write outside modelled RAM", a);
    if (sp_armed && a >= 0x0300 && a < 0x0400) page3_write(a);   // the harness block is the VM's own
    if (sp_armed && a < sp_floor &&
        ((a >= 0x0400 && a < 0x2000) || a >= bank0_end))
        stack_overflow("a write to", a);
    if (own_armed && !own_pages[a >> 8] && (a >> 8) != 0x01) own_fault(a);
    ram[a] = v;
}

uint16_t rd16(uint32_t a) { return static_cast<uint16_t>(rd8(a) | (rd8(a + 1) << 8)); }
void     wr16(uint32_t a, uint16_t v) { wr8(a, v & 0xFF); wr8(a + 1, v >> 8); }
uint32_t rd24(uint32_t a) { return rd16(a) | (static_cast<uint32_t>(rd8(a + 2)) << 16); }

// --- CPU ------------------------------------------------------------------------
// The interpreter itself is sim/cpu65816.h, shared with orcarun. This bus gives it
// the a2min world: 1 MB of RAM, the slot decoder, the Verilated card, and the
// card clock advancing with every instruction.
void dump_trace();
bool gsos_trap();
bool tool_trap();
void wdm_hook(uint8_t sig, uint32_t at);
GsosFs gsos;
bool gsos_on = false;                     // the VM's flag: GS/OS's file calls answered (A2MIN_MOUNT)
bool quit_called = false;                 // GS/OS's Quit ended the run

struct A2Bus {
    bool halted = false;

    uint8_t rd8(uint32_t a) { return ::rd8(a); }
    void    wr8(uint32_t a, uint8_t v) { ::wr8(a, v); }

    // RTS from the entry point lands on HALT_ADDR; that ends the run.
    bool trap(uint32_t pcaddr) {
        if (pcaddr == HALT_ADDR || pcaddr == HALT_ADDR + 1) { halted = true; return true; }
        if (pcaddr == own_entry && own_on) own_armed = true;
        if (pcaddr == 0xE100B0) return gsos_trap();
        if (pcaddr == 0xE10000) return tool_trap();
        return false;
    }

    void cycles(int n) { advance(n * CARD_CYCLES_PER_CPU_CYCLE); }
    void wdm(uint8_t sig, uint32_t at) { wdm_hook(sig, at); }

    [[noreturn]] void die(const char *what, uint32_t where) { dump_trace(); ::die(what, where); }
};

A2Bus bus;
Cpu65816<A2Bus> cpu(bus);

void dump_trace() { cpu.print_trace(stderr); }

void stack_overflow(const char *how, uint32_t a) {
    std::printf("error: C stack overflow: %s $%04X, under the VM's stack at $%04X, at pc $%06X (S=$%04X)\n",
                how, static_cast<unsigned>(a), sp_floor, cpu.pcaddr(), cpu.sp);
    std::fflush(stdout);
    std::exit(3);
}

// Page 3 was the harness's ($0300-$03FF, RESULT to STATS); since plan 2 the
// block is the VM's own global, and nothing a VM run does writes here -- on
// the IIgs page 3 is GS/OS's and ProDOS 8's.
void page3_write(uint32_t a) {
    std::printf("error: a write to $%04X, page 3, which no VM run touches, at pc $%06X\n",
                static_cast<unsigned>(a), cpu.pcaddr());
    std::fflush(stdout);
    std::exit(3);
}

void not_your_card(const char *how, uint32_t a) {
    std::printf("error: %s slot %d's registers, which is not set to Your Card, at $%06X, pc $%06X\n",
                how, slot_of(a), static_cast<unsigned>(a), cpu.pcaddr());
    std::fflush(stdout);
    std::exit(3);
}

void own_fault(uint32_t a) {
    std::printf("error: a write to $%06X, which no one owns, at pc $%06X\n",
                static_cast<unsigned>(a), cpu.pcaddr());
    std::fflush(stdout);
    std::exit(3);
}

// GS/OS's stack entry, as orcarun's: the return address, then the call number,
// then the parameter block's address on the stack; both are popped, and the
// error comes back in A with carry set (docs/GSOS.md).
bool gsos_trap() {
    const uint32_t ret = rd24(cpu.sp + 1);
    const uint16_t num = rd16(cpu.sp + 4);
    const uint32_t pb = (rd16(cpu.sp + 6) | (static_cast<uint32_t>(rd16(cpu.sp + 8)) << 16)) & 0xFFFFFF;
    if (num == 0x2029) { quit_called = true; bus.halted = true; return true; }   // Quit: the run is over
    // The console is always there (standard input, output and error, as a
    // shell or the launcher gives them, or .CONSOLE); a file needs a volume
    // (A2MIN_MOUNT).
    const bool console = num == 0x2037 ||
        ((num == 0x2012 || num == 0x2013 || num == 0x2014) && (rd16(pb + 2) & 0xFF00) == 0xFF00) ||
        (num == 0x2010 && GsosFs::is_console(gsos.gs_string(rd24(pb + 4))));
    if (!console && gsos.mounts.empty())
        die("a GS/OS file call with no volume mounted (A2MIN_MOUNT)", num);
    const uint16_t err = gsos.call(num, pb);
    cpu.sp = static_cast<uint16_t>(cpu.sp + 9);
    cpu.pc = static_cast<uint16_t>((ret & 0xFFFF) + 1);
    cpu.pbr = static_cast<uint8_t>(ret >> 16);
    cpu.a = err;
    cpu.c = err != 0;
    cpu.z = err == 0;
    return true;
}

// The Tool Locator's entry: the call number in X, the parameters on the stack
// over the return address, the results above them; the inputs are popped, and
// the error comes back in A with carry set (Apple IIgs Toolbox Reference). Only
// the Memory Manager calls the VM and its tests make; any other is a run that
// does something this machine does not model, so it stops, naming it.
bool tool_trap() {
    const uint16_t num = cpu.x;
    const uint32_t args = static_cast<uint32_t>(cpu.sp) + 4;   // over the 3-byte return address
    auto w = [&](int off) { return static_cast<uint16_t>(ram[args + off] | (ram[args + off + 1] << 8)); };
    auto l = [&](int off) { return w(off) | (static_cast<uint32_t>(w(off + 2)) << 16); };
    int nin = 0;
    auto rw = [&](int off, uint16_t v) { ram[args + nin + off] = v & 0xFF; ram[args + nin + off + 1] = v >> 8; };
    auto rl = [&](int off, uint32_t v) { rw(off, v & 0xFFFF); rw(off + 2, static_cast<uint16_t>(v >> 16)); };
    uint16_t err = 0;
    switch (num) {
    case 0x0202: nin = 0; rw(0, APP_UID); break;                        // MMStartUp -> user ID
    case 0x0902: {                                                     // NewHandle(size, uid, attr, loc)
        nin = 12;
        const uint32_t h = mm.alloc(l(8), w(6), w(4), l(0), err);
        rl(0, h);
        // GS/OS clears nothing it grants: junk, so a program that counts on
        // zeroes fails here and not only on a IIgs
        if (!err) if (const gsmem::Block *b = mm.find_by_handle(h))
            std::fill(ram.begin() + b->addr, ram.begin() + b->addr + b->size, static_cast<uint8_t>(0xA5));
        break;
    }
    case 0x1002: nin = 4; mm.dispose(l(0)); break;                     // DisposeHandle
    case 0x1B02: nin = 0; rl(0, mm.max_block()); break;                // FreeMem
    case 0x1C02: nin = 0; rl(0, mm.max_block()); break;                // MaxBlock
    case 0x1D02: nin = 0; rl(0, mm.pool.gen_hi); break;                // TotalMem
    default: {
        char what[64];
        std::snprintf(what, sizeof what, "a toolbox call a2min does not model ($%04X)", num);
        die(what, cpu.pcaddr());
    }
    }
    const uint32_t ret = static_cast<uint32_t>(ram[cpu.sp + 1]) | (ram[cpu.sp + 2] << 8) |
                         (static_cast<uint32_t>(ram[cpu.sp + 3]) << 16);
    cpu.sp = static_cast<uint16_t>(cpu.sp + 3 + nin);
    cpu.pc = static_cast<uint16_t>((ret & 0xFFFF) + 1);
    cpu.pbr = static_cast<uint8_t>(ret >> 16);
    cpu.a = err;
    cpu.c = err != 0;
    cpu.z = err == 0;
    return true;
}

// A program launched as GS/OS launches it (--run-app, load_app, and the VM's
// cvm.omf): entry != 0. The main segment is the load file's first, ORCA/C's
// blank segment: the code that is not in a `segment`, and every global.
struct AppLaunch {
    uint32_t entry = 0, dp = 0, dp_size = 0;
    uint32_t main_base = 0, main_len = 0;
    std::map<uint16_t, uint32_t> segbase;        // segment number -> where it was loaded
} app;

// --- Harness plumbing ----------------------------------------------------------------
// omf2bin's stub gives the program the stack from $BFFF down to $7000 (the
// VM's, docs/VM.md "The C stack"), and JSLs to its entry: that stack is the
// program's, and the tripwire arms at that entry (A2MIN_OWN). Only a flat
// image starts with the stub; the SP base is the one it loads.
void entry_stack() {
    mm.reserve(ENTRY_STACK_LO, 0xC000 - ENTRY_STACK_LO, APP_UID, 0xC000);
    const uint32_t start = (bank0_end + 0xFF) & ~0xFFu;
    uint32_t end = start + (bank0_free & ~0xFFu);
    if (bank0_end < 0x10000 && start <= ENTRY_STACK_LO) {
        if (end > ENTRY_STACK_LO && bank0_free_set)
            die("A2MIN_BANK0_FREE: more than bank 0 has between the program and the entry stack", end);
        if (end > ENTRY_STACK_LO) end = ENTRY_STACK_LO;
        mm.reserve(MM_BANK0_LO, LOAD_ADDR - MM_BANK0_LO, SYS_UID, 0xC000);
        if (ENTRY_STACK_LO > end) mm.reserve(end, ENTRY_STACK_LO - end, SYS_UID, 0xC000);
    }
    if (ram[LOAD_ADDR] == 0x18 && ram[LOAD_ADDR + 1] == 0xFB && ram[LOAD_ADDR + 0x0C] == 0x22)
        own_entry = ram[LOAD_ADDR + 0x0D] | (ram[LOAD_ADDR + 0x0E] << 8) | (ram[LOAD_ADDR + 0x0F] << 16);
}

bool load_image(const char *bin_path, size_t *size_out = nullptr) {
    std::ifstream bin(bin_path, std::ios::binary);
    if (!bin) { std::fprintf(stderr, "cannot open %s\n", bin_path); return false; }
    std::fill(ram.begin(), ram.end(), 0);
    const std::vector<uint8_t> image((std::istreambuf_iterator<char>(bin)),
                                     std::istreambuf_iterator<char>());
    if (image.empty()) { std::fprintf(stderr, "%s is empty\n", bin_path); return false; }
    // A multi-bank image from omf2bin (docs/TOOLCHAIN.md): "GSIM", a chunk count,
    // then (address, length, bytes) per chunk. Anything else is a flat image at
    // LOAD_ADDR; no raw program starts with those four bytes.
    if (image.size() >= 6 && std::memcmp(image.data(), "GSIM", 4) == 0) {
        size_t p = 4, total = 0;
        const unsigned count = image[p] | (image[p + 1] << 8);
        p += 2;
        for (unsigned c = 0; c < count; ++c) {
            if (p + 8 > image.size()) { std::fprintf(stderr, "%s: truncated GSIM chunk table\n", bin_path); return false; }
            const uint32_t addr = image[p] | (image[p + 1] << 8) | (image[p + 2] << 16) | (static_cast<uint32_t>(image[p + 3]) << 24);
            const uint32_t len  = image[p + 4] | (image[p + 5] << 8) | (image[p + 6] << 16) | (static_cast<uint32_t>(image[p + 7]) << 24);
            p += 8;
            if (p + len > image.size() || addr + len > RAM_BYTES) { std::fprintf(stderr, "%s: GSIM chunk at $%06X (%u bytes) does not fit\n", bin_path, addr, len); return false; }
            std::memcpy(&ram[addr], &image[p], len);
            if (len) mm.reserve(addr, len, APP_UID, 0xC000);
            if (addr < 0x10000) bank0_end = addr + len;
            p += len; total += len;
        }
        if (size_out) *size_out = total;
        entry_stack();
        return true;
    }
    for (size_t i = 0; i < image.size(); ++i) ram[LOAD_ADDR + i] = image[i];
    mm.reserve(LOAD_ADDR, static_cast<uint32_t>(image.size()), APP_UID, 0xC000);
    bank0_end = LOAD_ADDR + static_cast<uint32_t>(image.size());
    entry_stack();
    if (size_out) *size_out = image.size();
    return true;
}

// The harness block of the program just loaded: exactly one copy of its
// signature, the block $E0 under it. None is not the VM (or one from before
// plan 2); two would make every flag a guess.
bool find_harness(const char *what, uint32_t lo = 0, uint32_t hi = RAM_BYTES) {
    uint32_t found = 0;
    unsigned n = 0;
    for (uint32_t a = lo; a + 8 <= hi; ++a)
        if (ram[a] == 'A' && std::memcmp(&ram[a], HB_SIGNATURE, 8) == 0) { found = a; ++n; }
    if (n != 1 || found < HB_SIG) {
        std::fprintf(stderr, "%s: %s the harness block's signature %s; a2min needs exactly one\n",
                     what, n == 0 ? "no" : "more than one copy of", HB_SIGNATURE);
        return false;
    }
    hb_base = found - HB_SIG;
    return true;
}

// A2MIN_CARD_HALF=<bytes>: the card's heap half, a power of two from 512 KB
// to 8 MB (default 8 MB), which the card is built with (heap_half_log2) and
// reports by GEOMETRY; the heap memory is twice it. The tests whose point is
// filling a half run at 512 KB, where that is cheap.
unsigned card_half_log2() {
    const char *e = std::getenv("A2MIN_CARD_HALF");
    if (!e || !*e) return 23;
    char *end = nullptr;
    const unsigned long v = std::strtoul(e, &end, 0);
    if (*end == '\0')                       // all of it a number, not a number and then junk
        for (unsigned lg = 19; lg <= 23; ++lg)
            if (v == (1ul << lg)) return lg;
    std::fprintf(stderr, "A2MIN_CARD_HALF must be a power of two from 0x80000 to 0x800000\n");
    std::exit(2);
}

void bring_up_card() {
    const unsigned lg = card_half_log2();
    heap.resize(std::size_t{2} << lg);
    card = new Va2nix_card;
    card->heap_half_log2 = static_cast<uint8_t>(lg);
    card->clk = 0; card->rst_n = 0;
    card->c0n_addr = 0; card->c0n_read = 0; card->c0n_write = 0; card->c0n_wdata = 0;
    card->c8_addr = 0; card->mem_rdata = 0;
    for (int i = 0; i < 8; ++i) tick();
    card->rst_n = 1;
    tick();
    card_quiet = false;
    if (const char *e = std::getenv("A2MIN_EXACT_CLOCK")) exact_clock = (e[0] == '1');
}

// RTS from the entry point returns to HALT_ADDR, so seed the stack accordingly, then
// run to the halt or the budget.
bool trace_on = false;   // --trace-cpu: every instruction to stderr

// A2MIN_PROFILE=1: where the cycles actually go, by 256-byte page of the VM's
// own code. There is no symbol map for the ORCA/C output, so a page is the
// finest honest unit -- but it is enough to say WHICH routine, and that is the
// question a cycle total cannot answer. Built after four hypotheses about a
// superlinear cost were each disproved by a slow experiment: the instrument is
// cheaper than the guessing.
bool profile_on = false;
std::uint64_t pc_pages[256];      // the main bank's page (pc >> 8) -> instructions seen
std::uint64_t pc_other = 0;       // anything outside it
uint32_t pc_bank = 0;             // the main bank: bank 0 for a flat image, the main segment's launched

// A2MIN_SYMBOLS=<file.map> ("ADDRESS NAME" lines; orcabuild writes one next to
// the .bin from the linker's +S table): the profile by FUNCTION, in cycles, and
// who calls each one. The page profile could only say "half the time is at the
// tail of bank 0", which is four ORCA runtime helpers sharing a page; a helper
// is only fixable through its callers, so calls are counted per caller -- read
// from the JSL return address at the moment execution reaches a function's
// first byte (ORCA/C calls everything with JSL).
struct Sym { uint32_t addr; std::string name; };
std::vector<Sym> syms;
std::unordered_map<uint32_t, std::size_t> sym_at;             // first byte -> index
std::vector<std::vector<std::uint64_t>> prof_cycles(256);     // per bank, 64K, lazily
std::map<std::pair<std::size_t, std::size_t>, std::uint64_t> prof_calls;   // (caller, callee)
constexpr std::size_t NO_SYM = ~std::size_t{0};

std::size_t sym_of(uint32_t a) {
    auto it = std::upper_bound(syms.begin(), syms.end(), a,
                               [](uint32_t v, const Sym &s) { return v < s.addr; });
    return it == syms.begin() ? NO_SYM : static_cast<std::size_t>(it - syms.begin() - 1);
}

// Either "ADDRESS NAME" lines (omf2bin's .map) or, for a launched program, the
// linker's +S table (orcabuild's .sym), placed by the Loader's segment bases.
void load_symbols(const char *path) {
    std::ifstream f(path);
    if (!f) { std::fprintf(stderr, "a2min: cannot read A2MIN_SYMBOLS=%s\n", path); std::exit(2); }
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (text.find("Global symbol table") != std::string::npos) {
        for (const auto &s : omf::symbols(text, app.segbase)) syms.push_back({s.first, s.second});
    } else {
        std::istringstream in(text);
        std::string addr, name;
        while (in >> addr >> name) syms.push_back({static_cast<uint32_t>(std::strtoul(addr.c_str(), nullptr, 16)), name});
    }
    if (syms.empty()) { std::fprintf(stderr, "a2min: no symbols in A2MIN_SYMBOLS=%s\n", path); std::exit(2); }
    std::sort(syms.begin(), syms.end(), [](const Sym &a, const Sym &b) { return a.addr < b.addr; });
    for (std::size_t i = 0; i < syms.size(); ++i) sym_at.emplace(syms[i].addr, i);
}

// Called after each step with the instruction's address and its cycle cost.
void profile_step(uint32_t pa, std::uint64_t cyc) {
    auto &bank = prof_cycles[(pa >> 16) & 0xFF];
    if (bank.empty()) bank.assign(0x10000, 0);
    bank[pa & 0xFFFF] += cyc;
}

void profile_entry(uint32_t pa) {
    const auto it = sym_at.find(pa);
    if (it == sym_at.end()) return;
    // JSL pushed PBR, then PC-1 high, low: the return address sits at S+1..S+3.
    const uint32_t ret = (static_cast<uint32_t>(ram[(cpu.sp + 3) & 0xFFFF]) << 16 |
                          static_cast<uint32_t>(ram[(cpu.sp + 2) & 0xFFFF]) << 8 |
                          ram[(cpu.sp + 1) & 0xFFFF]) + 1;
    ++prof_calls[{sym_of(ret), it->second}];
}

void print_symbol_profile() {
    std::vector<std::uint64_t> cyc(syms.size(), 0);
    std::uint64_t unattributed = 0, total = 0;
    for (uint32_t b = 0; b < 256; ++b) {
        if (prof_cycles[b].empty()) continue;
        for (uint32_t o = 0; o < 0x10000; ++o) {
            const std::uint64_t c = prof_cycles[b][o];
            if (!c) continue;
            total += c;
            const std::size_t s = sym_of((b << 16) | o);
            if (s == NO_SYM) unattributed += c; else cyc[s] += c;
        }
    }
    std::vector<std::size_t> order(syms.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return cyc[a] > cyc[b]; });
    std::printf("  profile by function (A2MIN_SYMBOLS), CPU cycles; callers are counted calls\n");
    for (std::size_t k = 0; k < order.size() && k < 15 && cyc[order[k]]; ++k) {
        const std::size_t s = order[k];
        std::uint64_t ncalls = 0;
        std::vector<std::pair<std::uint64_t, std::size_t>> callers;
        for (const auto &e : prof_calls)
            if (e.first.second == s) { ncalls += e.second; callers.push_back({e.second, e.first.first}); }
        std::sort(callers.rbegin(), callers.rend());
        std::printf("    %5.1f%% %12llu  %-24s %9llu calls", 100.0 * cyc[s] / (total ? total : 1),
                    static_cast<unsigned long long>(cyc[s]), syms[s].name.c_str(),
                    static_cast<unsigned long long>(ncalls));
        for (std::size_t c = 0; c < callers.size() && c < 3; ++c)
            std::printf("%s %s %llu", c ? "," : "  <-", callers[c].second == NO_SYM ? "?" : syms[callers[c].second].name.c_str(),
                        static_cast<unsigned long long>(callers[c].first));
        std::printf("\n");
    }
    if (unattributed) std::printf("    %5.1f%% outside every symbol\n", 100.0 * unattributed / (total ? total : 1));
}

// The C VM's stack is a bank-0 block it asks the Memory Manager for (plan 2,
// docs/VM.md "The C stack", DECISIONS.md D31): the largest there is, up to
// VM_STACK_WANT, at least VM_STACK_LEAST, S checked against its floor +
// VM_STACK_MARGIN. It names the block in the harness block (HB_STACK_LO/HI),
// and a2min takes it from there when S moves into it. A VM run that takes S
// under the floor has written over something -- silently: when the stack was
// $0400-$1FFF, over the harness's flags, which turned GC stress and verb
// masks on mid-run, and STATS, which read 80 MB promoted, before the VM's own
// check saw it. So a2min stops such a run loudly: S under the floor, or a
// write by the VM to bank 0 under it that is not the program's -- page 3 (its
// own message: the harness block was there until plan 2, and on the IIgs it
// is GS/OS's), $0400-$1FFF, and the image's end up to the floor. 0: not yet
// (or another program).
bool sp_watch = false;                    // a VM run: its stack is the block it names
uint16_t sp_floor = 0, sp_top = 0;
uint16_t sp_low = 0xFFFF;                 // the lowest S of the VM's run
uint32_t bank0_end = 0x10000;             // where the image's bank-0 part ends
bool sp_armed = false;

// The default budget is a hang detector. It was 50M cycles when the card was
// clocked every cycle and 50M took two minutes; with the quiet clock it takes
// ~0.3 s, and eval-okay-foldlStrict -- which needs 86M -- was scored as an
// error for no reason but the budget. 500M costs ~2.5 s on a program that
// never halts. 2.5G (2026-10-26, Chris's call) because eval-okay-tail-call-1
// is not hung but slow: 100,000 calls at ~20,800 cycles each, linear, ~2.1G.
// Speed is its own roadmap item with its own gate; this is a hang detector,
// and a program that truly never halts now costs ~12 s. The mutation runners
// set their own budget.
bool run_to_halt(uint64_t budget = 2'500'000'000) {
    // A2MIN_BUDGET overrides the cycle budget: GC-stress runs of the C VM need more.
    if (const char *b = std::getenv("A2MIN_BUDGET")) budget = std::strtoull(b, nullptr, 0);
    if (const char *p = std::getenv("A2MIN_PROFILE")) profile_on = (p[0] == '1');
    pc_bank = app.entry ? app.main_base >> 16 : 0;
    if (const char *s = std::getenv("A2MIN_SYMBOLS"); s && *s && profile_on && syms.empty()) load_symbols(s);
    if (const char *b = std::getenv("A2MIN_BUSLOG")) buslog_on = (b[0] == '1');
    bus.halted = false;
    if (app.entry) {
        // GS/OS's launch: native, A the user ID, D the direct page, S its top,
        // DBR $00 (GS/OS promises the program none of its own), PBR/PC the
        // entry. An RTL from the entry lands on the halt.
        cpu.reset(0);
        cpu.e = false; cpu.m = false; cpu.xf = false;
        cpu.dbr = 0;
        cpu.dp = static_cast<uint16_t>(app.dp);
        cpu.sp = static_cast<uint16_t>(app.dp + app.dp_size - 1);
        cpu.push8(0);
        cpu.push16(static_cast<uint16_t>(HALT_ADDR - 1));
        cpu.a = APP_UID;
        cpu.pbr = static_cast<uint8_t>(app.entry >> 16);
        cpu.pc = static_cast<uint16_t>(app.entry & 0xFFFF);
    } else {
        cpu.reset(LOAD_ADDR);
        const uint16_t seed = HALT_ADDR - 1;
        cpu.push16(seed);
    }
    sp_armed = false;
    while (!bus.halted && cpu.cycles < budget) {
        if (sp_watch && !sp_floor) {                    // has the VM moved S into its block?
            const uint16_t lo = ram[hb_base + HB_STACK_LO] | (ram[hb_base + HB_STACK_LO + 1] << 8);
            const uint16_t hi = ram[hb_base + HB_STACK_HI] | (ram[hb_base + HB_STACK_HI + 1] << 8);
            if (lo && cpu.sp >= lo && cpu.sp <= hi) {
                sp_floor = lo;
                if (stack_room) {
                    if (stack_room < VM_STACK_MARGIN || lo + stack_room - 1 > cpu.sp)
                        die("A2MIN_STACK_ROOM: under the margin, or more than the block has", stack_room);
                    cpu.sp = static_cast<uint16_t>(lo + stack_room - 1);
                }
                sp_top = cpu.sp;
            }
        }
        if (sp_floor) {
            if (cpu.sp >= sp_floor) {                   // in the VM's stack
                sp_armed = true;
                if (cpu.sp < sp_low) sp_low = cpu.sp;
            } else if (sp_armed && cpu.sp >= 0x0200) stack_overflow("S", cpu.sp);
        }
        if (trace_on)
            std::fprintf(stderr, "%06X %02X %02X %02X %02X A=%04X X=%04X Y=%04X S=%04X D=%04X P=%02X\n", cpu.pcaddr(),
                         ram[cpu.pcaddr() & 0xFFFFF], ram[(cpu.pcaddr() + 1) & 0xFFFFF],
                         ram[(cpu.pcaddr() + 2) & 0xFFFFF], ram[(cpu.pcaddr() + 3) & 0xFFFFF],
                         cpu.a, cpu.x, cpu.y, cpu.sp, cpu.dp, cpu.packP());
        if (profile_on) {
            const std::uint32_t pa = cpu.pcaddr();
            if ((pa >> 16) == pc_bank) ++pc_pages[(pa >> 8) & 0xFF];
            else ++pc_other;
            if (!syms.empty()) {
                profile_entry(pa);
                const std::uint64_t c0 = cpu.cycles;
                cpu.step();
                profile_step(pa, cpu.cycles - c0);
                continue;
            }
        }
        cpu.step();
    }
    return bus.halted;
}

uint32_t r16at(uint32_t base, int off) { return static_cast<uint32_t>(ram[base + off]) | (static_cast<uint32_t>(ram[base + off + 1]) << 8); }
uint32_t r16(int off) { return r16at(RESULT, off); }
uint32_t r32(int off) { return r16(off) | (r16(off + 2) << 16); }

// --- Native-mode self-test -------------------------------------------------------------
//
//   a2min --selftest <bin>
//
// Runs target/tests/native_test.s, which exercises each native-mode feature and writes
// one 16-bit word per test into SELFTEST_RESULT. The EXPECTED values live here,
// derived by hand from the 65816's documented semantics, so a wrong interpreter and a
// wrong test cannot agree by construction: the assembly says what to do, this table
// says what the chip would have produced.
int selftest(const char *bin_path) {
    if (!load_image(bin_path)) return 2;
    bring_up_card();
    if (!run_to_halt()) { std::fprintf(stderr, "selftest: did not halt\n"); return 1; }

    struct Case { const char *name; uint16_t want; };
    const Case cases[] = {
        /*  0 */ { "LDA #imm is 16 bits wide",                 0xBEEF },
        /*  1 */ { "ADC wraps at 16 bits",                     0x0000 },  // $FFFF + 1
        /*  2 */ { "ADC carry-out is bit 16",                  0x0001 },
        /*  3 */ { "SEP #$20 keeps B; XBA swaps",              0x5612 },  // $1234 -> lda #$56 -> xba
        /*  4 */ { "TCD moves the direct page",                0xA5A5 },  // written at D+$10, read at $0D10
        /*  5 */ { "TDC reads D back",                         0x0D00 },
        /*  6 */ { "LDA [dp] follows a 24-bit pointer",        0x0BAD },  // bank 1
        /*  7 */ { "LDA [dp],Y indexes a 24-bit pointer",      0xC0DE },
        /*  8 */ { "STA long,X / LDA long across a bank",      0xF00D },  // $01FFFC + 4 = $020000
        /*  9 */ { "JSL/RTL into bank 1 and back",             0x0042 },
        /* 10 */ { "PLB: absolute addressing uses DBR",        0xD00D },
        /* 11 */ { "PEA then LDA sr,S",                        0x1234 },
        /* 12 */ { "LDA (sr,S),Y",                             0x5A5A },
        /* 13 */ { "LDX #imm / STX are 16 bits wide",          0xABCD },
        /* 14 */ { "MVN copies 16 bytes into bank 1",          0x0F0E },  // bytes 14,15 of 0..15
        /* 15 */ { "MVP copies 16 bytes downward",             0x0100 },  // bytes 0,1
        /* 16 */ { "16-bit RMW: INC ASL ROL DEC LSR ROR",      0x8001 },  // ROR must land in bit 15
        /* 17 */ { "16-bit CMP compares the whole word",       0x0001 },  // $0100 >= $00FF
        /* 18 */ { "PHD/PLD round-trip",                       0x0500 },
        /* 19 */ { "TCS/TSC round-trip",                       0x01F0 },
        /* 20 */ { "PEI pushes the word at dp",                0x7777 },
        /* 21 */ { "PER pushes a PC-relative address",         0x0001 },  // per L; pla; sbc #L; inc
        /* 22 */ { "BRL skips the poison",                     0x600D },
        /* 23 */ { "JML into bank 1 and JML back",             0x1111 },
        /* 24 */ { "TXY/TYX",                                  0x1357 },
        /* 25 */ { "XCE to emulation narrows A",               0x0034 },  // only the low byte is stored
        /* 26 */ { "XCE to emulation narrows X",               0x0078 },
        /* 27 */ { "B survives the emulation round-trip",      0x1234 },
        /* 28 */ { "abs,X with a 16-bit X",                    0x2468 },  // $0800 + $0300
        /* 29 */ { "(dp),Y with a 16-bit Y",                   0x9999 },
        /* 30 */ { "(dp,X)",                                   0x2468 },
        /* 31 */ { "dp,X with a 16-bit X",                     0x4242 },  // $00 + $0C00
        /* 32 */ { "abs,Y with a 16-bit Y",                    0x4343 },
        /* 33 */ { "16-bit SBC borrows across the word",       0xFFFF },  // 0 - 1
        /* 34 */ { "SBC leaves carry clear on borrow",         0x0000 },
        /* 35 */ { "16-bit PHA/PLA",                           0xCAFE },
        /* 36 */ { "16-bit PHX/PLY crosses registers",         0xF00F },
        /* 37 */ { "X narrowed by the emulation round-trip",   0x0078 },  // high byte gone after REP
        /* 38 */ { "ADC carry is bit 16, not bit 8",           0x0000 },  // $00FF + 1
        /* 39 */ { "TSB sets bits; Z from A AND M before",     0xFFFF },  // $0F0F | $F0F0, Z=1
        /* 40 */ { "TRB clears bits; Z from A AND M before",   0xFF01 },  // $FFFF & ~$00FF, Z=0
    };

    int fails = 0;
    std::printf("native-mode self-test: %s\n", bin_path);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const uint16_t got = static_cast<uint16_t>(r16at(SELFTEST_RESULT, static_cast<int>(2 * i)));
        const bool ok = (got == cases[i].want);
        std::printf("  %2zu %-42s %s  (want %04X got %04X)\n", i, cases[i].name,
                    ok ? "ok  " : "FAIL", cases[i].want, got);
        if (!ok) ++fails;
    }
    std::printf("  status byte: $%02X, %llu instructions, %llu cycles\n", ram[RESULT_STAT],
                static_cast<unsigned long long>(cpu.instructions),
                static_cast<unsigned long long>(cpu.cycles));

    card->final();
    delete card;

    if (ram[RESULT_STAT] != 0x01) { std::fprintf(stderr, "selftest: status $%02X\n", ram[RESULT_STAT]); ++fails; }
    if (fails) { std::fprintf(stderr, "SELFTEST FAIL: %d\n", fails); return 1; }
    std::printf("SELFTEST OK: native mode\n");
    return 0;
}

// --- Nix-syntax printer over the two spaces -----------------------------------------
//
// The VM reports a deep-forced value by pointer (BYTECODE.md "Result reporting");
// this walks the object graph and prints it the way `nix-instantiate --eval
// --strict` would, which is what the corpus's .exp files contain. A pointer with
// bit 31 set is in CPU RAM (bank 1 young, bank 0 static); one without is on the
// card (promoted, docs/VM.md), and is read from the card's heap model.
bool is_mature(uint32_t ptr) { return ptr != 0 && !(ptr & 0x80000000u); }

uint8_t mem8(uint32_t ptr, uint32_t off) {
    if (is_mature(ptr)) return heap.peek(ptr + off);
    const uint32_t a = (ptr & 0xFFFFFF) + off;
    return a < RAM_BYTES ? ram[a] : 0;
}
uint32_t mem32(uint32_t ptr, uint32_t off) {
    return static_cast<uint32_t>(mem8(ptr, off)) | (static_cast<uint32_t>(mem8(ptr, off + 1)) << 8) |
           (static_cast<uint32_t>(mem8(ptr, off + 2)) << 16) | (static_cast<uint32_t>(mem8(ptr, off + 3)) << 24);
}
uint32_t ram32(uint32_t a) {
    if (a + 3 >= RAM_BYTES) return 0;   // a corrupt pointer must not take the harness down
    return static_cast<uint32_t>(ram[a]) | (static_cast<uint32_t>(ram[a + 1]) << 8) |
           (static_cast<uint32_t>(ram[a + 2]) << 16) | (static_cast<uint32_t>(ram[a + 3]) << 24);
}

std::string quote_nix(const std::string &s) {
    std::string out = "\"";
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '$': if (i + 1 < s.size() && s[i + 1] == '{') out += "\\$"; else out += '$'; break;
            default: out += c;
        }
    }
    return out + "\"";
}

bool is_nix_identifier(const std::string &s) {
    // What Nix's printer quotes: its keywords. `or` is not one (it is contextual).
    static const char *keywords[] = { "if", "then", "else", "assert", "with", "let", "in", "rec", "inherit" };
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '\'' || c == '-')) return false;
    for (const char *k : keywords) if (s == k) return false;
    return true;
}

std::string nix_string_bytes(uint32_t ptr) {
    const uint32_t len = (mem32(ptr, 0) >> 8) & 0x3FFFFF;
    if (len > 0x10000) return "<OOB>";
    std::string s; s.reserve(len);
    for (uint32_t i = 0; i < len; ++i) s += static_cast<char>(mem8(ptr, 4 + i));
    return s;
}

// Printing happens after errors too, when a container may still carry the VM's
// transient marks in aux bits 22-23 (HEAP.md) -- mask them, and never index
// past memory on a corrupt pointer.
//
// A non-empty list or set printed once is «repeated» ever after, as Nix 2.13+
// prints it (printValue's `seen`, one set for the whole value). Without that,
// a set with two self-references is a walk of 2^64 calls: the depth limit
// bounds its depth, not its breadth, and eval-okay-cycle-display-cppnix-2.13
// held the scoreboard for its whole 600 s timeout -- 99% of a 10-minute run.
// A function prints as Nix prints it: <PRIMOP> for a primop, <PRIMOP-APP> for
// one given some of its arguments, <LAMBDA> otherwise. A primop is a lambda
// here, so the generator says which chunks are a primop's (BYTECODE.md "Chunk
// kinds"); this maps each such chunk's code offset in the image -- what a
// LAMBDA's code pointer holds -- to its kind. Empty when the image has none.
std::map<uint16_t, uint8_t> chunk_kind;

void read_chunk_kinds(const std::vector<uint8_t> &nbc) {
    auto u16 = [&](size_t o) { return o + 2 <= nbc.size() ? nbc[o] | (nbc[o + 1] << 8) : 0; };
    auto u32 = [&](size_t o) { return static_cast<uint32_t>(u16(o)) | (static_cast<uint32_t>(u16(o + 2)) << 16); };
    chunk_kind.clear();
    const uint32_t kinds = u32(12);
    const unsigned n = u16(4);
    if (kinds == 0 || kinds + n > nbc.size()) return;
    for (unsigned i = 0; i < n; ++i) {
        if (nbc[kinds + i] != 1 && nbc[kinds + i] != 2) continue;   // a primop's; 3 and 4 are lambda bodies (toXML's)
        size_t q = u32(20 + 4 * i);    // the chunk table, after the 20-byte header
        const unsigned consts = u16(q);
        q += 4;
        for (unsigned k = 0; k < consts && q < nbc.size(); ++k)
            q += (nbc[q] == 0x01 || nbc[q] == 0x0D) ? 9 : 3 + u16(q + 1);   // K_INT, K_FLOAT; K_STRING, K_PATH
        chunk_kind[static_cast<uint16_t>(q)] = nbc[kinds + i];
    }
}

std::string fmt_value(uint32_t ptr, int depth, std::unordered_set<uint32_t> &seen);
std::string fmt_value(uint32_t ptr, int depth) {
    std::unordered_set<uint32_t> seen;
    return fmt_value(ptr, depth, seen);
}
// Its limits are the target's printer's (print.c), which must print what this
// prints: a value nested past 1,000 is <DEEP>, a list or set counting more
// than $4000 is not one (<OOB>).
std::string fmt_value(uint32_t ptr, int depth, std::unordered_set<uint32_t> &seen) {
    if (depth > 1000) return "<DEEP>";
    if (ptr == 0) return "<NULLPTR>";
    const uint8_t tag = mem8(ptr, 0);
    const uint32_t aux = (mem32(ptr, 0) >> 8) & 0x3FFFFF;
    if (aux > 0x4000 && (tag == TAG_LIST || tag == TAG_ATTRS)) return "<OOB>";
    switch (tag) {
        case TAG_INT: {
            uint64_t u = 0;
            for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(mem8(ptr, 4 + i)) << (8 * i);
            return std::to_string(static_cast<long long>(static_cast<int64_t>(u)));
        }
        case TAG_FLOAT: {                       // Nix's printer: ostream << double (docs/FLOAT.md)
            uint64_t u = 0;
            for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(mem8(ptr, 4 + i)) << (8 * i);
            double d;
            std::memcpy(&d, &u, 8);
            std::ostringstream o;
            o << d;
            return o.str();
        }
        case TAG_BOOL: return mem8(ptr, 4) ? "true" : "false";
        case TAG_NULL: return "null";
        case TAG_STRING: return quote_nix(nix_string_bytes(ptr));
        case TAG_PATH: return nix_string_bytes(ptr);
        case TAG_LIST: {
            if (aux == 0) return "[ ]";
            if (!seen.insert(ptr).second) return "«repeated»";
            std::string s = "[";
            for (uint32_t i = 0; i < aux; ++i) s += " " + fmt_value(mem32(ptr, 4 + 4 * i), depth + 1, seen);
            return s + " ]";
        }
        case TAG_ATTRS: {
            if (aux == 0) return "{ }";
            if (!seen.insert(ptr).second) return "«repeated»";
            std::string s = "{";
            for (uint32_t i = 0; i < aux; ++i) {
                const uint32_t np = mem32(ptr, 4 + 8 * aux + 4 * i);
                const std::string name = np ? nix_string_bytes(np) : "<NULLPTR>";
                s += " " + (is_nix_identifier(name) ? name : quote_nix(name)) + " = " +
                     fmt_value(mem32(ptr, 4 + 4 * aux + 4 * i), depth + 1, seen) + ";";
            }
            return s + " }";
        }
        case TAG_THUNK: return "<CODE>";
        case TAG_LAMBDA: {
            const auto k = chunk_kind.find(static_cast<uint16_t>(mem32(ptr, 4)));   // CL_CODE
            if (k == chunk_kind.end()) return "<LAMBDA>";
            return k->second == 1 ? "<PRIMOP>" : "<PRIMOP-APP>";
        }
        case TAG_INDIRECT: return fmt_value(mem32(ptr, 4), depth + 1, seen);
        case TAG_BLACKHOLE: return "<CYCLE>";
        default: { char b[16]; std::snprintf(b, sizeof b, "<?%02X>", tag); return b; }
    }
}

// --- L4: run one .nbc fixture on the 65816 VM --------------------------------------
//
//   a2min --run-nbc <cvm.omf> <fixture.nbc>
//
// Loads the VM (target/vm/c, flattened by omf2bin) at $2000, puts the fixture
// in the image region when the VM has its regions (the WDM, below), runs to
// the halt, and
// prints the VM's answer in Nix syntax on a `result:` line (or `error: E_NAME`), which
// is what scripts/scoreboard.py compares with the corpus's .exp files. The result
// contract is BYTECODE.md "Result reporting".
//
// a2min --lex VM file.nix instead puts the SOURCE in its region (SRC_BASE) and
// asks the VM for its tokens (vm.h FRONT_MODE_ADDR): the on-target compiler's
// first stage, printed as `nbc --tokens` prints rnix's, less the names
// (docs/COMPILER.md, scripts/front-diff.py).
// The VM's regions (target/vm/c/memory.c), as its harness block names them
// once it has them: the slots of HB_REGION.
constexpr int RG_IMAGE = 2, RG_SOURCE = 5, RG_FRONT_OUT = 7;
uint32_t region(int i);
uint8_t front_mode = 0;                   // 0 run the image; 1 --lex; 2 --cst; 3 --ast; 4 --compile;
                                          // 5 --run-nix, compiled on the target and run;
                                          // 6 --repl, lines typed (M3);
                                          // 7 --sig, Ed25519 vectors (ED25519.md)
const char *compile_out = nullptr;       // --compile's image file
// What the VM printed (A2MIN_PRINT) against what a2min prints: a line each.
// A difference is an error line of its own, which the scoreboard counts.
bool printed_as(const std::string &want) {
    if (gsos.console_out == want + "\n") return true;
    std::printf("error: PRINTER: the VM printed [%s] where a2min prints [%s]\n",
                gsos.console_out.c_str(), want.c_str());
    return false;
}

// The run's input, held until the VM has its regions: at its WDM $A2
// (memory.c regions_init) a2min puts the .nbc image in the image region, or
// the source and its name in the source region, where the harness block now
// says they are. On a IIgs WDM does nothing; any other operand is a program
// a2min does not know.
std::vector<uint8_t> wdm_image, wdm_src;
std::string wdm_name;
bool wdm_seen = false;
uint32_t region(int i) { return static_cast<uint32_t>(ram32(hb_base + HB_REGION + 4 * i)) & 0xFFFFFF; }
void wdm_hook(uint8_t sig, uint32_t at) {
    if (sig != 0xA2 || !hb_base || wdm_seen) die("a WDM a2min does not know, or a second", at);
    wdm_seen = true;
    if (!wdm_image.empty())
        std::copy(wdm_image.begin(), wdm_image.end(), ram.begin() + region(RG_IMAGE));
    if (!wdm_src.empty() || !wdm_name.empty()) {
        const uint32_t at_src = region(RG_SOURCE);
        std::copy(wdm_src.begin(), wdm_src.end(), ram.begin() + at_src);
        std::copy(wdm_name.begin(), wdm_name.end(), ram.begin() + at_src + 0xFF00);
        ram[at_src + 0xFF00 + wdm_name.size()] = 0;
    }
}

bool load_vm(const char *path);             // the VM, launched or flat (below)

// The VM's error codes' names (opcodes.h), as an error line gives them
const char *error_name(uint8_t code) {
    static const char *names[] = { "E_NONE?", "E_BADOP", "E_TYPE", "E_DIVZERO",
                                   "E_INFREC", "E_NOMEM", "E_BADNBC", "E_NOCARD",
                                   "E_ASSERT", "E_THROW", "E_ABORT", "E_NOATTR",
                                   "E_INDEX", "E_NOVAR", "E_UNSUP", "E_OVERFLOW",
                                   "E_DUPATTR", "E_REGEX", "E_GSOS", "E_TOML", "E_FILE",
                                   "E_PARSE" };
    return code < sizeof(names) / sizeof(names[0]) ? names[code] : "E_?";
}
// a2min --sig: the cycles a vector may take, for the budget (ED25519.md
// "Measured": a check with no card)
constexpr uint64_t SIG_BUDGET = 1'000'000'000;

int run_nbc(const char *vm_path, const char *nbc_path, bool gc_stress) {
    if (!load_vm(vm_path)) return 2;
    own_on = true;                              // the VM writes only what it was given (plan 2)
    your_card_only = true;                      // and reaches only the card's slot (Task 5)
    // Every flag, so the block's own defaults (the REPL, GS/OS, printing: what
    // the IIgs runs with, where nobody sets them) never leak into a run.
    for (uint32_t i = HB_GC_STRESS; i < HB_FLAGS_END; ++i) ram[hb_base + i] = 0;
    sp_watch = true;                            // the C VM's stack, once it names it (docs/VM.md)
    sp_floor = sp_top = 0;
    sp_low = 0xFFFF;
    // The VM collects at every bytecode boundary when this byte is set (gc.c),
    // which turns every fixture into a collector test.
    // A2MIN_GC_PERIOD=k makes that every k-th boundary instead (vm.h gc_due):
    // with k = 1 every value is promoted before it can be stored young, so the
    // remembered set is never used; k = 2 or 3 leaves some stores young (D20).
    unsigned period = 1;
    if (const char *k = std::getenv("A2MIN_GC_PERIOD")) {
        period = static_cast<unsigned>(std::strtoul(k, nullptr, 0));
        if (period < 1 || period > 255) { std::fprintf(stderr, "A2MIN_GC_PERIOD must be 1..255\n"); return 2; }
    }
    ram[hb_base + HB_GC_STRESS] = gc_stress ? static_cast<uint8_t>(period) : 0;
    // A2MIN_VERB_MASK makes the VM refuse card verbs and do them on the CPU
    // instead (vm.h VERB_*), which is how checks.verb-economics prices a verb on
    // a real program; A2MIN_NO_CARD empties the card's slot (still set to Your
    // Card, its registers reading $00), so card_find()
    // comes up empty and promotion falls back to an in-RAM collection.
    if (const char *m = std::getenv("A2MIN_VERB_MASK"))
        ram[hb_base + HB_VERB_MASK] = static_cast<uint8_t>(std::strtoul(m, nullptr, 0));
    if (const char *n = std::getenv("A2MIN_NO_CARD"))
        if (n[0] == '1') card_absent = true;    // the slot is Your Card's, and empty
    if (const char *f = std::getenv("A2MIN_FLOAT_SLOT"); f && *f) {
        float_slot = std::atoi(f);
        if (float_slot < 1 || float_slot > 7 || float_slot == card_slot) {
            std::fprintf(stderr, "A2MIN_FLOAT_SLOT must be a slot 1..7 other than the card's\n");
            return 2;
        }
    }
    if (const char *r = std::getenv("A2MIN_CARD_REFUSE"); r && *r)
        refuse_verb = static_cast<int>(std::strtoul(r, nullptr, 0));
    // A2MIN_RSET_LIMIT shrinks the VM's remembered set (vm.h RSET_LIMIT_ADDR) so
    // that it fills: the full-set path collects mid-instruction, which a normal
    // run of the fixtures never reaches, so without this it would go untested.
    if (const char *r = std::getenv("A2MIN_RSET_LIMIT"))
        ram[hb_base + HB_RSET_LIMIT] = static_cast<uint8_t>(std::strtoul(r, nullptr, 0));
    // A2MIN_RESERVE_STRESS=1: every nursery_reserve() in the VM collects, needed
    // or not (vm.h RESERVE_STRESS_ADDR). Each reserve is a mid-instruction
    // collection at a point its caller claims holds nothing live in a C local;
    // this is what tests that claim, the way GC stress tests the boundaries.
    if (const char *r = std::getenv("A2MIN_RESERVE_STRESS"))
        ram[hb_base + HB_RESERVE_STRESS] = (r[0] == '1') ? 1 : 0;
    // A2MIN_MATURE_STRESS=k: every k-th promotion is followed by a collection
    // of mature space, needed or not (vm.h MATURE_STRESS_ADDR). With GC stress
    // that is every fixture run through the card's moving collector.
    if (const char *m = std::getenv("A2MIN_MATURE_STRESS")) {
        const unsigned k = static_cast<unsigned>(std::strtoul(m, nullptr, 0));
        if (k > 255) { std::fprintf(stderr, "A2MIN_MATURE_STRESS must be 0..255\n"); return 2; }
        ram[hb_base + HB_MATURE_STRESS] = static_cast<uint8_t>(k);
    }
    // A2MIN_MOUNT=<prefix>=<dir>: GS/OS answers the file calls from <dir>,
    // mounted at that pathname prefix (docs/GSOS.md); without it there is no
    // GS/OS (vm.h GSOS_ADDR) and those builtins are E_GSOS by name (D26).
    // The on-target compiler's modes mount the host's root at /h as well, for
    // its imports (SRC_NAME, below): always for --ast and --compile, which are
    // diffed against nbc reading the host's files; for --run-nix only where
    // there is a GS/OS -- with none, the compiler finds none either, as on a
    // machine without one, and an import is the primop's E_GSOS at run time.
    // A2MIN_PRINT=1: the VM prints its answer itself (print.c, vm.h PRINT_ADDR)
    // to standard output through GS/OS, and that must be what a2min prints --
    // the target's printer held to this one, in every mode a run can be in.
    const char *pr = std::getenv("A2MIN_PRINT");
    const bool target_print = (pr && pr[0] == '1' && (front_mode == 0 || front_mode == 5)) || front_mode == 6;
    ram[hb_base + HB_PRINT] = target_print ? 1 : 0;         // --repl: the VM's printing is its only output
    const char *mount = std::getenv("A2MIN_MOUNT");
    if (mount && *mount && !gsos.mount(mount)) { std::fprintf(stderr, "A2MIN_MOUNT must be /prefix=dir\n"); return 2; }
    if (front_mode == 3 || front_mode == 4 || (front_mode == 5 && !gsos.mounts.empty())) gsos.mount("/h=/");
    if (!gsos.mounts.empty() || target_print || front_mode == 7) {     // the console is there with no volume too
        gsos_on = true;
        ram[hb_base + HB_GSOS] = gsos.mounts.empty() ? 0 : 1;
    }
    // --sig: the vectors, as --repl's lines are typed; A2MIN_SIG_TRACE=1 has the
    // VM print each check's A, R, S and k too (vm.h SIG_TRACE_ADDR). A check
    // costs hundreds of millions of cycles with no card: the budget, a hang
    // detector, is the default's and SIG_BUDGET a vector.
    uint64_t budget = 2'500'000'000;
    if (front_mode == 7) {
        if (const char *t = std::getenv("A2MIN_SIG_TRACE")) ram[hb_base + HB_SIG_TRACE] = (t[0] == '1') ? 1 : 0;
        std::ifstream f(nbc_path, std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", nbc_path); return 2; }
        gsos.console_in.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        for (std::size_t i = 0; i < gsos.console_in.size(); ++i)
            if (gsos.console_in[i] == '\n') budget += SIG_BUDGET;
        ram[hb_base + HB_FRONT_MODE] = front_mode;
    } else if (front_mode == 6) {           // --repl: what is typed, from the file or standard input
        if (nbc_path) {
            std::ifstream f(nbc_path, std::ios::binary);
            if (!f) { std::fprintf(stderr, "cannot open %s\n", nbc_path); return 2; }
            gsos.console_in.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        } else {
            gsos.console_in.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
        }
        ram[hb_base + HB_FRONT_MODE] = front_mode;
    } else if (front_mode) {
        std::ifstream f(nbc_path, std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", nbc_path); return 2; }
        const std::vector<uint8_t> src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (src.size() > 0xFF00) { std::fprintf(stderr, "%s: %zu bytes; the source bank holds 65,280\n", nbc_path, src.size()); return 2; }
        wdm_src = src;
        {   // its name (front.h SRC_NAME), at the top of the source bank: for --ast,
            // its GS/OS pathname under the host root mounted at /h -- its imports
            // resolve against it, wherever they lead -- else its last component
            std::string name(nbc_path);
            char real[4096];
            if (front_mode >= 3 && realpath(nbc_path, real)) name = std::string("/h") + real;
            else name = name.substr(name.find_last_of('/') + 1);
            if (name.size() > 255) { std::fprintf(stderr, "%s: a pathname of 256 bytes or more\n", nbc_path); return 2; }
            wdm_name = name;
        }
        ram[hb_base + HB_FRONT_MODE] = front_mode;
        ram[hb_base + HB_SRC_LEN] = static_cast<uint8_t>(src.size());
        ram[hb_base + HB_SRC_LEN + 1] = static_cast<uint8_t>(src.size() >> 8);
    } else {
        std::ifstream f(nbc_path, std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", nbc_path); return 2; }
        const std::vector<uint8_t> nbc((std::istreambuf_iterator<char>(f)),
                                       std::istreambuf_iterator<char>());
        if (nbc.empty() || nbc.size() > NBC_MAX) {
            std::fprintf(stderr, "%s: %zu bytes; the VM accepts 1..%zu\n", nbc_path, nbc.size(), NBC_MAX);
            return 2;
        }
        wdm_image = nbc;
        read_chunk_kinds(nbc);
    }
    bring_up_card();
    const bool halted = run_to_halt(budget);
    card->final();
    delete card;
    const uint32_t NBC_BASE = region(RG_IMAGE), FRONT_OUT = region(RG_FRONT_OUT);
    if (front_mode == 5 && wdm_seen) {      // the image the target compiled, for the printer's lambdas
        const uint32_t n = std::min<uint32_t>(r16at(NBC_BASE, 8) | (r16at(NBC_BASE, 10) << 16), NBC_MAX);
        read_chunk_kinds(std::vector<uint8_t>(&ram[NBC_BASE], &ram[NBC_BASE] + n));
    }
    // The VM quit before it ran -- no regions, or no stack: it said why, on
    // standard output
    if (quit_called && (!wdm_seen || !sp_floor)) {
        std::fwrite(gsos.console_out.data(), 1, gsos.console_out.size(), stdout);
        return 1;
    }

    if (front_mode == 7) {                  // --sig: the verdicts as the VM wrote them
        std::fwrite(gsos.console_out.data(), 1, gsos.console_out.size(), stdout);
        std::fprintf(stderr, "a2min --sig %s: %llu instructions, %llu CPU cycles\n", nbc_path,
                     static_cast<unsigned long long>(cpu.instructions), static_cast<unsigned long long>(cpu.cycles));
        if (sp_floor && sp_low <= sp_top)       // how deep a check goes (ed25519.c ED_STACK)
            std::fprintf(stderr, "  stack: lowest S $%04X, %u bytes under the top\n", sp_low, sp_top - sp_low);
        if (profile_on && !syms.empty()) print_symbol_profile();     // after the verdicts
        if (!halted) { std::printf("error: did not halt\n"); return 1; }
        if (ram[hb_base + HB_STAT] == 0xFF) { std::printf("error: %s\n", error_name(ram[hb_base + HB_STAT + 1])); return 1; }
        if (ram[hb_base + HB_STAT] != 0x01) { std::printf("error: status $%02X\n", ram[hb_base + HB_STAT]); return 1; }
        return 0;
    }
    if (front_mode == 6) {                  // the session as the VM wrote it, and nothing else
        std::fwrite(gsos.console_out.data(), 1, gsos.console_out.size(), stdout);
        // the phase counters are each line's own (vm_once clears them): the last line's
        if (gsos.console_opened)            // what MAME's screen would show: text, or not
            std::fprintf(stderr, "a2min --repl: on .CONSOLE, the display: %s\n",
                         !(newvideo & 0x80) && txtset ? "text" : "super hi-res, the text unseen");
        std::fprintf(stderr, "a2min --repl: %llu instructions, %llu CPU cycles; the last line: %u collections, "
                     "%u bytes promoted, %u of mature space; the session: %u of mature space\n",
                     static_cast<unsigned long long>(cpu.instructions), static_cast<unsigned long long>(cpu.cycles),
                     ram32(hb_base + HB_STATS), ram32(hb_base + HB_STATS + 8), ram32(hb_base + HB_STATS + 32), compacts);
        if (!halted) { std::printf("error: did not halt\n"); return 1; }
        return 0;
    }
    std::printf("a2min --run-nbc %s: %llu instructions, %llu CPU cycles, %llu slot accesses\n",
                nbc_path, static_cast<unsigned long long>(cpu.instructions),
                static_cast<unsigned long long>(cpu.cycles),
                static_cast<unsigned long long>(slot_accesses));
    print_verbs();
    // How deep the C stack went, from where it started in its block: what
    // stack-stress.sh sweeps over, and what a program's nesting costs (VM.md
    // "The C stack").
    if (sp_floor && sp_low <= sp_top)
        std::printf("  stack: lowest S $%04X, %u bytes under the top\n", sp_low, sp_top - sp_low);
    // Where the Memory Manager put the regions (HB_REGION's order: nursery,
    // stage, image, windows, scratch, source, front, front_out, the
    // compiler's scratch): their banks
    if (wdm_seen) {
        std::printf("  regions:");
        for (int i = 0; i < 9; ++i) std::printf(" $%02X", region(i) >> 16);
        std::printf("\n");
    }
    // The VM's phase counters (target/vm/c/vm.h STATS_ADDR, in the harness block): how many times each
    // expensive thing happened. Printed even when the run did not halt, which is
    // when they matter most -- a cycle total alone cannot say WHERE it went.
    {
        const uint32_t c = ram32(hb_base + HB_STATS), b = ram32(hb_base + HB_STATS + 4), pb = ram32(hb_base + HB_STATS + 8),
                       v = ram32(hb_base + HB_STATS + 12), vb = ram32(hb_base + HB_STATS + 16),
                       to = ram32(hb_base + HB_STATS + 20), f = ram32(hb_base + HB_STATS + 24),
                       rs = ram32(hb_base + HB_STATS + 28), mc = ram32(hb_base + HB_STATS + 32);
        // Printed unconditionally: a run stopped by the budget is the case
        // these exist for, and the counters are live at STATS so they are valid
        // whether or not the VM reached its exit.
        if (true)
            std::printf("  phases: %u collections (%u from a full remembered set), "
                        "%u bytes promoted, %u of mature space; %u window copies moving %u bytes, "
                        "%u ring turnovers; %u thunks forced; %u fields remembered\n",
                        c, b, pb, mc, v, vb, to, f, rs);
    }
    if (profile_on) {
        // Top pages by instruction count, so a routine can be identified from the
        // layout even without a symbol map: the main segment's bank, where the
        // code no `segment` names and the runtime routines are.
        std::vector<std::pair<std::uint64_t, int>> v;
        for (int i = 0; i < 256; ++i) if (pc_pages[i]) v.push_back({pc_pages[i], i});
        std::sort(v.rbegin(), v.rend());
        std::printf("  profile: bank $%02X by page (top %zu of %zu), %llu instructions outside it\n",
                    pc_bank, v.size() < 8 ? v.size() : 8, v.size(),
                    static_cast<unsigned long long>(pc_other));
        for (size_t i = 0; i < v.size() && i < 8; ++i)
            std::printf("    $%02X%02X00-$%02X%02XFF %12llu  %5.1f%%\n", pc_bank, v[i].second, pc_bank, v[i].second,
                        static_cast<unsigned long long>(v[i].first),
                        100.0 * v[i].first / cpu.instructions);
        if (!syms.empty()) print_symbol_profile();
    }
    if (buslog_on) {
        std::uint64_t bursts = 0, bytes = 0;
        std::vector<std::pair<std::uint64_t, uint32_t>> v;
        for (const auto &e : bl_reads) { bursts += e.second.first; bytes += e.second.second; v.push_back({e.second.second, e.first}); }
        std::sort(v.rbegin(), v.rend());
        std::printf("  buslog: %llu DATA bytes read in %llu bursts from %zu card addresses; top by bytes:\n",
                    static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(bursts), bl_reads.size());
        for (std::size_t i = 0; i < v.size() && i < 10; ++i) {
            const auto &e = bl_reads[v[i].second];
            std::printf("    $%06X %8llu bytes %6llu reads  (%llu bytes each)\n", v[i].second,
                        static_cast<unsigned long long>(e.second), static_cast<unsigned long long>(e.first),
                        static_cast<unsigned long long>(e.first ? e.second / e.first : 0));
        }
    }
    if (!halted) { std::printf("error: did not halt\n"); return 1; }

    const uint8_t status = ram[hb_base + HB_STAT];
    if (status == 0xFF) {
        const uint8_t code = ram[hb_base + HB_STAT + 1];
        const char *name = error_name(code);
        cpu.print_trace(stdout);
        {
            // DIAG (target/vm/c/main.c): pc offset, vsp, rsp, nfree, fstack_n, catch_n,
            // then the value stack's address, so the top entries can be printed.
            const uint32_t dv = r16at(hb_base + HB_DIAG, 2), vbase = ram32(hb_base + HB_DIAG + 12);
            std::printf("\n  pc=%04X vsp=%u rsp=%u nfree=%04X fstack=%u catch=%u sp=%04X\n",
                        r16at(hb_base + HB_DIAG, 0), dv, r16at(hb_base + HB_DIAG, 4), r16at(hb_base + HB_DIAG, 6), r16at(hb_base + HB_DIAG, 8),
                        r16at(hb_base + HB_DIAG, 10), cpu.sp);
            for (uint32_t i = dv; i > 0 && i + 3 > dv; --i)
                std::printf("  stack[%u] = %08X %s\n", dv - i, ram32(vbase + 4 * (i - 1)),
                            fmt_value(ram32(vbase + 4 * (i - 1)), 0).c_str());
        }
        std::string line = std::string("error: ") + name;
        if (code == 0x09 || code == 0x0A || code == 0x12)   // a message, or E_GSOS's builtin, in RESULT
            line += " " + fmt_value(ram32(hb_base + HB_RESULT), 0);
        if (target_print && !printed_as(line)) return 1;
        std::printf("%s\n", line.c_str());
        return 1;
    }
    if (status != 0x01) { std::printf("error: status $%02X\n", status); return 1; }

    if (front_mode == 1) {                  // a token a line: kind, start, length
        const uint32_t n = r16at(hb_base + HB_RESULT, 0);
        uint32_t start = 0;
        std::string out;
        char line[32];
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t len = ram[FRONT_OUT + 3 * i + 1] | (ram[FRONT_OUT + 3 * i + 2] << 8);
            std::snprintf(line, sizeof line, "%u %u %u\n", ram[FRONT_OUT + 3 * i], start, len);
            out += line;
            start += len;
        }
        std::fputs(out.c_str(), stdout);
        return 0;
    }
    if (front_mode == 2) {                  // the tree in preorder: depth, kind, start, length
        const uint32_t n = r16at(hb_base + HB_RESULT, 0);
        std::string out;
        char line[40];
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t r = NBC_BASE + 7 * i;
            std::snprintf(line, sizeof line, "%u %u %u %u\n", r16at(r, 0), ram[r + 2], r16at(r, 3), r16at(r, 5));
            out += line;
        }
        std::fputs(out.c_str(), stdout);
        return 0;
    }
    if (front_mode == 3) {                  // the AST, one S-expression line
        const uint32_t n = r16at(hb_base + HB_RESULT, 0);
        std::string out(reinterpret_cast<const char *>(&ram[NBC_BASE]), n);
        std::printf("%s\n", out.c_str());
        return 0;
    }
    if (front_mode == 4) {                  // the image, as nbc -o writes it
        const uint32_t n = r16at(hb_base + HB_RESULT, 0);
        if (compile_out) {
            std::ofstream f(compile_out, std::ios::binary);
            f.write(reinterpret_cast<const char *>(&ram[NBC_BASE]), n);
            if (!f) { std::fprintf(stderr, "cannot write %s\n", compile_out); return 2; }
        }
        std::printf("image: %u bytes\n", n);
        return 0;
    }
    const std::string value = fmt_value(ram32(hb_base + HB_RESULT), 0);
    if (target_print && !printed_as(value)) return 1;
    std::printf("result: %s\n", value.c_str());
    return 0;
}

// --- Launch an OMF program as GS/OS does ------------------------------------------
//
//   a2min --run-app <load-file>
//
// The Loader orcarun has (sim/omf_load.h) loads it: each static segment a block
// of its own where the Memory Manager grants it -- locked and fixed, inside one
// bank when the linker asks (banksize $10000, as ORCA's does), page-aligned for
// an ALIGN of a page or more, never in bank 0 or 1 -- and every relocation
// applied. RAM starts zeroed, so what no record writes (DS) is zero, as the
// Loader leaves it. The direct-page/stack segment, or 4 KB when there is none,
// comes from bank 0, which is otherwise GS/OS's but for A2MIN_BANK0_FREE bytes
// (default the VM's whole stack) left to the program. The launch is
// run_to_halt's (AppLaunch). Quit ends the run; an RTL from the entry is an
// error, since under GS/OS there is nothing to return to.
[[noreturn]] void app_fatal(const char *fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "a2min: ");
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
    std::exit(2);
}

struct A2Host {
    static constexpr uint16_t user_id = APP_UID;
    static uint8_t  r8(uint32_t a) { return ram[a & 0xFFFFFF]; }
    static uint16_t r16(uint32_t a) { return static_cast<uint16_t>(r8(a) | (r8(a + 1) << 8)); }
    static uint32_t r32(uint32_t a) { return r16(a) | (static_cast<uint32_t>(r16(a + 2)) << 16); }
    static void w8(uint32_t a, uint8_t v) { ram[a & 0xFFFFFF] = v; }
    static void w16(uint32_t a, uint16_t v) { w8(a, v & 0xFF); w8(a + 1, v >> 8); }
    static void w24(uint32_t a, uint32_t v) { w16(a, v & 0xFFFF); w8(a + 2, (v >> 16) & 0xFF); }
    template <class... A> [[noreturn]] static void fatal(const char *fmt, A... a) { app_fatal(fmt, a...); }
};

bool load_app(const char *path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path); return false; }
    const std::vector<uint8_t> image((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::fill(ram.begin(), ram.end(), 0);
    // Bank 0 as GS/OS leaves it to an application: one free run at its top,
    // under $C000 -- the direct page and stack, then A2MIN_BANK0_FREE bytes --
    // and the rest GS/OS's.
    uint32_t dp_size = 0x1000;
    for (const omf::Segment &s : omf::parse<A2Host>(image, path))
        if (!s.express && (s.kind & 0x1F) == 0x12) dp_size = std::max<uint32_t>(s.length, 1);
    const uint32_t run = ((dp_size + 0xFF) & ~0xFFu) + (bank0_free & ~0xFFu);
    if (run > MM_BANK0_HI - MM_BANK0_LO)
        app_fatal("A2MIN_BANK0_FREE: the stack and %u bytes are more than bank 0 has", bank0_free);
    if (MM_BANK0_HI - run > MM_BANK0_LO) mm.reserve(MM_BANK0_LO, MM_BANK0_HI - run - MM_BANK0_LO, SYS_UID, 0xC000);
    const omf::Loaded L = omf::load<A2Host>(image, path, [&](const omf::Segment &s, uint32_t size, bool dpstack) {
        uint16_t attr = 0xC000 | (dpstack ? 0x0005 : 0x0000);   // locked, fixed; the DP/stack in bank 0, page-aligned
        if (s.align >= 0x100) attr |= 0x0004;
        if (s.banksize == 0x10000) attr |= 0x0010;
        uint16_t err;
        const uint32_t h = mm.alloc(size, APP_UID, attr, 0, err);
        if (!h) app_fatal("%s: no room for segment %u (%u bytes): error $%04X", path, s.segnum, size, err);
        const uint32_t at = A2Host::r32(h);
        app.segbase[s.segnum] = at;
        if (!dpstack && !app.main_len) { app.main_base = at; app.main_len = size; }
        return at;
    });
    app.entry = L.entry;
    app.dp = L.dp_addr;
    app.dp_size = L.dp_size;
    if (!app.dp_size) {
        uint16_t err;
        const uint32_t h = mm.alloc(0x1000, APP_UID, 0xC005, 0, err);
        if (!h) app_fatal("%s: no room in bank 0 for the 4 KB direct page and stack: error $%04X", path, err);
        app.dp = A2Host::r32(h);
        app.dp_size = 0x1000;
    }
    own_entry = L.entry;
    bank0_end = app.dp + app.dp_size;           // bank 0 above it is free, then the program's stack
    return true;
}

// The VM, from either form: its OMF load file launched as GS/OS launches it
// (cvm.omf, plan 2), or a flat or GSIM image at $2000 behind omf2bin's stub.
// The harness block is found in the main segment, or anywhere in the image.
bool is_omf(const char *path) {
    std::ifstream f(path, std::ios::binary);
    uint8_t h[0x30] = {};
    if (!f.read(reinterpret_cast<char *>(h), sizeof h)) return false;
    // a v1/v2 header: four-byte numbers, little-endian; a flat image starts
    // with the stub's CLC XCE, a GSIM image with "GSIM"
    return h[0x0E] == 4 && (h[0x0F] == 1 || h[0x0F] == 2) && h[0x20] == 0 &&
           !(h[0] == 0x18 && h[1] == 0xFB) && std::memcmp(h, "GSIM", 4) != 0;
}

bool load_vm(const char *path) {
    if (is_omf(path)) return load_app(path) && find_harness(path, app.main_base, app.main_base + app.main_len);
    return load_image(path) && find_harness(path);
}

int run_app(const char *path) {
    if (!load_app(path)) return 2;
    your_card_only = true;                      // a GS/OS application reaches only Your Card's slot
    bring_up_card();
    const bool halted = run_to_halt();
    card->final();
    delete card;
    std::printf("a2min --run-app %s: %llu instructions, %llu CPU cycles\n", path,
                static_cast<unsigned long long>(cpu.instructions),
                static_cast<unsigned long long>(cpu.cycles));
    std::fwrite(gsos.console_out.data(), 1, gsos.console_out.size(), stdout);
    if (!halted) { std::printf("error: did not halt\n"); return 1; }
    if (!quit_called) { std::printf("error: the program returned instead of calling Quit\n"); return 3; }
    return 0;
}

// --- Run a bare binary and report the result area ---------------------------------
//
//   a2min --run-bin <bin>
//
// The general entry for programs that are not the VM: load at $2000, run to the
// halt, print the status byte and the first 16 bytes of RESULT. The ORCA/C smoke
// test (docs/TOOLCHAIN.md) checks its answers against this output.
int run_bin(const char *bin_path) {
    if (!load_image(bin_path)) return 2;
    bring_up_card();
    const bool halted = run_to_halt();
    card->final();
    delete card;
    std::printf("a2min --run-bin %s: %llu instructions, %llu CPU cycles\n", bin_path,
                static_cast<unsigned long long>(cpu.instructions),
                static_cast<unsigned long long>(cpu.cycles));
    if (!halted) { std::printf("error: did not halt\n"); return 1; }
    if (quit_called) {                      // a GS/OS program: what it wrote, and Quit is success
        std::fwrite(gsos.console_out.data(), 1, gsos.console_out.size(), stdout);
        return 0;
    }
    std::printf("status: $%02X\nresult:", ram[RESULT_STAT]);
    for (int i = 0; i < 16; ++i) std::printf(" %02X", ram[RESULT + i]);
    std::printf("\n");
    return ram[RESULT_STAT] == 0x01 ? 0 : 1;
}

// --- Benchmark mode for the D5 verb-economics gate ---
//
//   a2min --bench-mul64 <bin> <a> <b>
//
// Runs a 65816 software 64x64 multiply with the operands poked into $0340/$0348,
// checks the product at $0300 against the host's own int64 multiply, and reports CPU
// cycles. That number is what ALU64's bus cost is judged against.
int bench_mul64(const char *bin_path, uint64_t a, uint64_t b, const char *label) {
    if (!load_image(bin_path)) return 2;
    for (int i = 0; i < 8; ++i) {
        ram[0x0340 + i] = static_cast<uint8_t>(a >> (8 * i));
        ram[0x0348 + i] = static_cast<uint8_t>(b >> (8 * i));
    }
    bring_up_card();
    if (!run_to_halt()) { std::fprintf(stderr, "bench: did not halt\n"); return 1; }

    uint64_t got = 0;
    for (int i = 0; i < 8; ++i) got |= static_cast<uint64_t>(ram[RESULT + i]) << (8 * i);
    const uint64_t want = a * b;    // wrapping, the same signed or unsigned

    std::printf("bench mul64 (%s): %llu x %llu\n", label,
                static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
    std::printf("  status       : $%02X\n", ram[RESULT_STAT]);
    std::printf("  instructions : %llu\n", static_cast<unsigned long long>(cpu.instructions));
    std::printf("  CPU cycles   : %llu   <-- the 65816's cost\n",
                static_cast<unsigned long long>(cpu.cycles));
    std::printf("  want         : %016llx\n", static_cast<unsigned long long>(want));
    std::printf("  got          : %016llx\n", static_cast<unsigned long long>(got));

    card->final();
    delete card;

    if (ram[RESULT_STAT] != 0x01 || got != want) {
        std::fprintf(stderr, "BENCH FAIL: software multiply is wrong\n");
        return 1;
    }
    std::printf("BENCH OK\n");
    return 0;
}

// --- The D6 measurement: what fraction of allocated bytes crosses the bus? ---
//
//   a2min --bench-nursery <bin>
//
// Runs target/tests/nursery_bench.s, which allocates a workload in CPU RAM, keeps a
// little of it live, collects and promotes. The program reports allocated and promoted
// bytes; this harness counts slot accesses independently and then walks the promoted
// block on the card to verify the graph arrived intact with every young pointer
// translated -- a promoter that streamed the right byte COUNT but the wrong pointers
// would look perfect by the counts alone.
int bench_nursery(const char *bin_path) {
    if (!load_image(bin_path)) return 2;
    bring_up_card();
    if (!run_to_halt()) { std::fprintf(stderr, "bench: did not halt\n"); return 1; }

    const uint32_t allocd = r16(0), promoted = r16(2);
    const uint32_t nobj = r16(4), nprom = r16(6);
    const uint32_t base = r32(8), root0 = r32(12);

    std::printf("bench nursery (D6: the generational boundary is the slot connector)\n");
    std::printf("  status            : $%02X\n", ram[RESULT_STAT]);
    std::printf("  CPU cycles        : %llu\n", static_cast<unsigned long long>(cpu.cycles));
    std::printf("  allocated         : %u bytes in %u objects   (nursery, fast RAM)\n", allocd, nobj);
    std::printf("  promoted          : %u bytes in %u objects   (crossed the bus)\n", promoted, nprom);
    std::printf("  bus accesses      : %llu total\n", static_cast<unsigned long long>(slot_accesses));
    if (allocd)
        std::printf("  crossed the bus   : %.1f%% of allocated bytes\n",
                    100.0 * static_cast<double>(promoted) / static_cast<double>(allocd));
    std::printf("  card block base   : %08x, root0 -> %08x\n", base, root0);

    // --- verify the promoted graph on the card ---
    // Expected: 2 LISTs of 2, and the INTs they reference. The two root lists
    // (indices 3 and 7) reference ints[3],ints[0] and ints[7&3],ints[8&3] -- the
    // SAME two INTs -- so exactly 2 distinct INTs survive and each must appear on
    // the card once: 2x12 + 2x12 = 48 bytes. Sharing across separate roots is the
    // more valuable case to have exercised.
    bool ok = (ram[RESULT_STAT] == 0x01);
    int lists = 0, ints = 0, bad_ptr = 0, bad_tag = 0;
    for (uint32_t off = 0; off < promoted;) {
        const uint32_t at = base + off;
        const uint8_t tag = heap.peek(at);
        const uint32_t aux = heap.peek32(at) >> 8;
        uint32_t size = 8;
        if (tag == TAG_INT) { size = 12; ++ints; }
        else if (tag == TAG_LIST) {
            size = 4 + 4 * aux; ++lists;
            for (uint32_t k = 0; k < aux; ++k) {
                const uint32_t p = heap.peek32(at + 4 + 4 * k);
                if ((p & 0x80000000u) || p < base || p >= base + promoted) ++bad_ptr;
                else if (heap.peek(p) != TAG_INT) ++bad_ptr;
            }
        } else { ++bad_tag; }
        off += size;
    }
    std::printf("  on the card       : %d lists, %d ints, %d bad pointers, %d bad tags\n",
                lists, ints, bad_ptr, bad_tag);
    ok &= (lists == 2 && ints == 2 && bad_ptr == 0 && bad_tag == 0);
    ok &= (root0 >= base && root0 < base + promoted && heap.peek(root0) == TAG_LIST);
    ok &= (promoted == 48 && allocd == 600 && nprom == 4 && nobj == 50);
    // The bus must have carried each promoted byte exactly once, plus a small fixed
    // overhead (card scan, RESERVE, two address-register loads).
    ok &= (slot_accesses >= promoted && slot_accesses <= promoted + 32);

    card->final();
    delete card;

    if (!ok) { std::fprintf(stderr, "BENCH FAIL: promoted graph is not what was expected\n"); return 1; }
    std::printf("BENCH OK: %u of %u bytes crossed the bus; the rest died in the nursery\n",
                promoted, allocd);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    mm.on_change = own_change;
    if (const char *o = std::getenv("A2MIN_OWN")) own_on = (o[0] == '1');
    if (const char *t = std::getenv("A2MIN_MM_TOP")) mm.top_down = (t[0] == '1');
    if (const char *t = std::getenv("A2MIN_NO_STD")) gsos.no_std = (t[0] == '1');
    if (const char *b = std::getenv("A2MIN_BANK0_FREE"); b && *b) {
        bank0_free = std::strtoul(b, nullptr, 0);
        bank0_free_set = true;
    }
    if (const char *r = std::getenv("A2MIN_STACK_ROOM"); r && *r) stack_room = std::strtoul(r, nullptr, 0);
    if (const char *b = std::getenv("A2MIN_RAM_BANKS"); b && *b) {
        const unsigned long n = std::strtoul(b, nullptr, 0);
        if (n < 1 || n > 0x7E) { std::fprintf(stderr, "A2MIN_RAM_BANKS must be 1..126\n"); return 2; }
        mm.pool.gen_hi = static_cast<uint32_t>((n + 2) << 16);
    }
    gsos.rd = [](uint32_t a) { return rd8(a); };
    gsos.wr = [](uint32_t a, uint8_t v) { wr8(a, v); };
    if (argc > 1 && std::string(argv[1]) == "--trace-cpu") { trace_on = true; --argc; ++argv; }

    if (argc >= 3 && std::string(argv[1]) == "--selftest")
        return selftest(argv[2]);

    if (argc >= 3 && std::string(argv[1]) == "--bench-nursery")
        return bench_nursery(argv[2]);

    if (argc >= 3 && std::string(argv[1]) == "--run-bin")
        return run_bin(argv[2]);

    if (argc >= 3 && std::string(argv[1]) == "--run-app")
        return run_app(argv[2]);

    if (argc >= 4 && std::string(argv[1]) == "--run-nbc")
        return run_nbc(argv[2], argv[3], false);
    if (argc >= 4 && std::string(argv[1]) == "--run-nbc-gc-stress")
        return run_nbc(argv[2], argv[3], true);
    if (argc >= 4 && std::string(argv[1]) == "--lex") {
        front_mode = 1;
        return run_nbc(argv[2], argv[3], false);
    }
    if (argc >= 4 && std::string(argv[1]) == "--cst") {
        front_mode = 2;
        return run_nbc(argv[2], argv[3], false);
    }
    if (argc >= 4 && std::string(argv[1]) == "--ast") {
        front_mode = 3;
        return run_nbc(argv[2], argv[3], false);
    }
    if (argc >= 4 && std::string(argv[1]) == "--compile") {    // [out.nbc]: the image written there
        front_mode = 4;
        compile_out = argc >= 5 ? argv[4] : nullptr;
        return run_nbc(argv[2], argv[3], false);
    }
    if (argc >= 3 && (std::string(argv[1]) == "--repl" || std::string(argv[1]) == "--repl-gc-stress")) {
        front_mode = 6;                     // M3: [input], else standard input; the transcript out
        return run_nbc(argv[2], argc >= 4 ? argv[3] : nullptr, std::string(argv[1]) == "--repl-gc-stress");
    }
    if (argc >= 4 && std::string(argv[1]) == "--sig") {
        front_mode = 7;                     // test only: Ed25519 vectors, a verdict a line (ED25519.md)
        return run_nbc(argv[2], argv[3], false);
    }
    if (argc >= 4 && (std::string(argv[1]) == "--run-nix" || std::string(argv[1]) == "--run-nix-gc-stress")) {
        front_mode = 5;                     // a .nix compiled by the VM, then run by it: one run
        return run_nbc(argv[2], argv[3], std::string(argv[1]) == "--run-nix-gc-stress");
    }

    if (argc >= 5 && (std::string(argv[1]) == "--bench-mul64" || std::string(argv[1]) == "--bench-mul64-native"))
        return bench_mul64(argv[2],
                           std::strtoull(argv[3], nullptr, 0),
                           std::strtoull(argv[4], nullptr, 0),
                           std::string(argv[1]) == "--bench-mul64" ? "8-bit emulation mode"
                                                                    : "16-bit native mode");

    // --- M2: the store-path demo against the golden vector ---
    const char *bin_path = (argc > 1) ? argv[1] : "target/build/storepath_demo_headless.bin";
    const char *vec_path = (argc > 2) ? argv[2] : "tests/vectors/l1.txt";
    if (argc > 3) card_slot = std::atoi(argv[3]);

    size_t image_size = 0;
    if (!load_image(bin_path, &image_size)) {
        std::fprintf(stderr, "build it with: just asm-headless\n");
        return 2;
    }

    // --- expected answer, from the golden vectors (which came from real nix) ---
    std::string expect;
    {
        std::ifstream vec(vec_path);
        std::string line;
        while (std::getline(vec, line)) {
            if (line.rfind("SP ", 0) != 0) continue;
            if (line.find("nix-on-an-apple-iigs") == std::string::npos) continue;
            std::istringstream ls(line);
            std::string k, fp;
            ls >> k >> fp >> expect;
            break;
        }
    }
    if (expect.empty()) {
        std::fprintf(stderr, "no nix-on-an-apple-iigs vector in %s\n", vec_path);
        return 2;
    }

    bring_up_card();

    std::printf("a2min: %s (%zu bytes) at $%04X, card in slot %d\n",
                bin_path, image_size, LOAD_ADDR, card_slot);

    if (!run_to_halt()) {
        std::fprintf(stderr, "a2min: ran %llu CPU cycles without halting\n",
                     static_cast<unsigned long long>(cpu.cycles));
        return 1;
    }

    // --- check ---
    const uint8_t status = ram[RESULT_STAT];
    std::string got(reinterpret_cast<char *>(&ram[RESULT]), 32);

    std::printf("  instructions : %llu\n", static_cast<unsigned long long>(cpu.instructions));
    std::printf("  CPU cycles   : %llu\n", static_cast<unsigned long long>(cpu.cycles));
    std::printf("  slot accesses: %llu\n", static_cast<unsigned long long>(slot_accesses));
    std::printf("  status byte  : $%02X\n", status);
    std::printf("  expected     : %s\n", expect.c_str());
    std::printf("  got          : %s\n", got.c_str());

    card->final();
    delete card;

    if (status != 0x01) {
        std::fprintf(stderr, "M2 FAIL: demo reported status $%02X, expected $01\n", status);
        return 1;
    }
    if (got != expect) {
        std::fprintf(stderr, "M2 FAIL: store path mismatch\n");
        return 1;
    }

    std::printf("\nM2 PASS: 65816 machine code drove the RTL to a store path "
                "identical to upstream nix\n");
    return 0;
}
