// The card's modular-arithmetic engine alone (docs/ED25519.md "The engine"):
// rtl/mmengine.v Verilated, driven through its load and read ports and its
// start/done handshake, as the card drives it.
//
//   mm_test <mm-ed25519.txt> <rsa.txt>
//
// ED <label> <A> <R> <S> <k> <verdict> (tests/vectors/mm-ed25519.txt): A, R, S
// and k into words 0-15, 16-31, 32-47, 48-63, word i of each = its bytes 2i
// and 2i+1; program 0; the verdict (0 ok, 1 a-invalid, 2 mismatch) compared.
//
// RSA <bits> <n> <s> <s^65537 mod n> (tests/vectors/rsa.txt, big-endian hex):
// n's word count to word 0, n to words 256.., s to 512..; program 1; words
// 768.. compared with the last field. The engine is general or these fail.
//
// Every line runs on one engine, one after another, never reset between them:
// no state may pass from one check to the next (Review Focus 4). A program
// that does not finish in its budget fails, never passes; so does one that
// starts without busy, or with a verdict other than 8'hFF. Programs 2-15 do
// not exist and must halt with verdict 8'hFF. Prints the cycles each program
// took, then MM OK, or the first line that differs and MM FAILED.

#include "Vmmengine.h"
#include "verilated.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

Vmmengine *dut = nullptr;
uint64_t cycles = 0;

constexpr int PROG_ED25519_VERIFY = 0;
constexpr int PROG_RSA_PUB = 1;
constexpr uint64_t BUDGET = 20000000;      // cycles a program may take (~0.5 s at 40 MHz)
constexpr double CLOCK_HZ = 40e6;          // the card's clock (HARDWARE.md HW-8)

void tick() {
    dut->clk = 0;
    dut->eval();
    dut->clk = 1;
    dut->eval();
    ++cycles;
}

void load(unsigned addr, unsigned word) {
    dut->ld_we = 1;
    dut->ld_addr = addr;
    dut->ld_data = word;
    tick();
    dut->ld_we = 0;
}

// rd_data is the word at the rd_addr of the previous edge.
unsigned read_word(unsigned addr) {
    dut->rd_addr = addr;
    tick();
    return dut->rd_data;
}

int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 64 hex digits in encoding order (byte 0 first) -> 16 words, word i = bytes 2i, 2i+1.
bool enc_words(const std::string &h, std::vector<unsigned> &w) {
    if (h.size() != 64) return false;
    w.assign(16, 0);
    for (int i = 0; i < 32; ++i) {
        const int hi = hexval(h[2 * i]), lo = hexval(h[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        w[i / 2] |= static_cast<unsigned>(hi * 16 + lo) << (8 * (i % 2));
    }
    return true;
}

// Big-endian hex, a multiple of 4 digits -> words, least significant first.
bool be_words(const std::string &h, std::vector<unsigned> &w) {
    if (h.empty() || h.size() % 4 != 0) return false;
    const size_t n = h.size() / 4;
    w.assign(n, 0);
    for (size_t i = 0; i < n; ++i) {
        unsigned v = 0;
        for (size_t k = 0; k < 4; ++k) {
            const int d = hexval(h[h.size() - 4 * (i + 1) + k]);
            if (d < 0) return false;
            v = v * 16 + static_cast<unsigned>(d);
        }
        w[i] = v;
    }
    return true;
}

// Start a program and wait for done. Returns false if it did not finish in
// BUDGET cycles or the handshake was wrong; *took = cycles from start to done.
bool run(int prog, uint64_t *took, std::string *why) {
    dut->prog = static_cast<uint8_t>(prog);
    dut->start = 1;
    tick();
    dut->start = 0;
    const uint64_t c0 = cycles;
    if (!dut->busy || dut->done || dut->verdict != 0xFF) {
        *why = "after start: busy " + std::to_string(dut->busy) + ", done " +
               std::to_string(dut->done) + ", verdict " + std::to_string(dut->verdict) +
               " (want 1, 0, 255)";
        return false;
    }
    while (!dut->done) {
        tick();
        if (cycles - c0 > BUDGET) {
            *why = "no done in " + std::to_string(BUDGET) + " cycles";
            return false;
        }
    }
    *took = cycles - c0;
    if (dut->busy) {
        *why = "done while busy";
        return false;
    }
    return true;
}

double ms(uint64_t c) { return 1000.0 * static_cast<double>(c) / CLOCK_HZ; }

struct Span {
    uint64_t lo = UINT64_MAX, hi = 0, sum = 0, n = 0;
    void add(uint64_t c) { lo = std::min(lo, c); hi = std::max(hi, c); sum += c; ++n; }
};

int failed(const std::string &what) {
    std::printf("%s\nMM FAILED\n", what.c_str());
    return 1;
}

} // namespace

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: mm_test <mm-ed25519.txt> <rsa.txt>\n");
        return 2;
    }
    dut = new Vmmengine;
    dut->rst_n = 0;
    dut->start = 0;
    dut->ld_we = 0;
    for (int i = 0; i < 4; ++i) tick();
    dut->rst_n = 1;
    tick();
    if (dut->busy || dut->done) return failed("after reset: busy or done");

    // --- Ed25519: program 0 ---
    static const char *names[] = {"ok", "a-invalid", "mismatch"};
    Span span[3];
    int lines = 0;
    {
        std::ifstream f(argv[1]);
        if (!f) return failed(std::string("cannot read ") + argv[1]);
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream in(line);
            std::string tag, label, hA, hR, hS, hk;
            int want = -1;
            in >> tag >> label >> hA >> hR >> hS >> hk >> want;
            std::vector<unsigned> v[4];
            if (tag != "ED" || want < 0 || want > 2 || !enc_words(hA, v[0]) || !enc_words(hR, v[1]) ||
                !enc_words(hS, v[2]) || !enc_words(hk, v[3]))
                return failed("not an ED line: " + line);
            for (int r = 0; r < 4; ++r)
                for (int i = 0; i < 16; ++i) load(16 * r + i, v[r][i]);
            uint64_t took = 0;
            std::string why;
            if (!run(PROG_ED25519_VERIFY, &took, &why)) return failed(label + ": " + why);
            if (dut->verdict != want)
                return failed(label + ": verdict " + std::to_string(dut->verdict) + ", want " +
                              std::to_string(want) + " (" + std::to_string(took) + " cycles)");
            span[want].add(took);
            ++lines;
        }
    }
    std::printf("ED25519_VERIFY (program 0): %d lines, each verdict as its vector says\n", lines);
    for (int v = 0; v < 3; ++v) {
        if (span[v].n == 0) continue;
        std::printf("  %-9s %3llu lines, %llu..%llu cycles (mean %llu), %.1f ms at 40 MHz at most\n",
                    names[v], static_cast<unsigned long long>(span[v].n),
                    static_cast<unsigned long long>(span[v].lo), static_cast<unsigned long long>(span[v].hi),
                    static_cast<unsigned long long>(span[v].sum / span[v].n), ms(span[v].hi));
    }
    if (lines == 0) return failed("no ED lines");

    // --- RSA: program 1 ---
    int rsa = 0;
    {
        std::ifstream f(argv[2]);
        if (!f) return failed(std::string("cannot read ") + argv[2]);
        std::string line;
        int lineno = 0;
        while (std::getline(f, line)) {
            ++lineno;
            if (line.empty() || line[0] == '#') continue;
            std::istringstream in(line);
            std::string tag, hn, hs, he;
            int bits = 0;
            in >> tag >> bits >> hn >> hs >> he;
            std::vector<unsigned> n, s, e;
            if (tag != "RSA" || !be_words(hn, n) || !be_words(hs, s) || !be_words(he, e) ||
                n.size() != s.size() || n.size() != e.size() || n.size() * 16 != static_cast<size_t>(bits) ||
                n.size() > 256)
                return failed("not an RSA line: line " + std::to_string(lineno));
            const std::string label = "RSA-" + std::to_string(bits) + " (rsa.txt line " + std::to_string(lineno) + ")";
            load(0, static_cast<unsigned>(n.size()));
            for (size_t i = 0; i < n.size(); ++i) {
                load(256 + i, n[i]);
                load(512 + i, s[i]);
            }
            uint64_t took = 0;
            std::string why;
            if (!run(PROG_RSA_PUB, &took, &why)) return failed(label + ": " + why);
            for (size_t i = 0; i < e.size(); ++i) {
                const unsigned got = read_word(768 + i);
                if (got != e[i]) {
                    char buf[160];
                    std::snprintf(buf, sizeof buf, ": word %zu is %04x, want %04x (%llu cycles)", i, got, e[i],
                                  static_cast<unsigned long long>(took));
                    return failed(label + buf);
                }
            }
            std::printf("RSA_PUB (program 1): %s, s^65537 mod n as openssl says: %llu cycles, %.1f ms at 40 MHz\n",
                        label.c_str(), static_cast<unsigned long long>(took), ms(took));
            ++rsa;
        }
    }
    if (rsa == 0) return failed("no RSA lines");

    // A program the ROM does not have halts at once with no verdict (8'hFF),
    // which no caller may take for a pass.
    for (int p = 2; p < 16; ++p) {
        uint64_t took = 0;
        std::string why;
        if (!run(p, &took, &why)) return failed("program " + std::to_string(p) + ": " + why);
        if (dut->verdict != 0xFF)
            return failed("program " + std::to_string(p) + " (none): verdict " + std::to_string(dut->verdict) +
                          ", want 255");
    }
    std::printf("programs 2-15: none, each halts with verdict 255\n");

    std::printf("MM OK\n");
    delete dut;
    return 0;
}
