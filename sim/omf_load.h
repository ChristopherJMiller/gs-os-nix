// omf_load.h -- the OMF Loader orcarun and a2min share (plan 2, Task 6).
//
// GS/OS's System Loader, as much of it as ORCA's linker needs: an OMF v1 or v2
// load file's segments, each placed where the caller says, filled from every
// record the linker emits, every relocation applied, and jump-table entries
// turned into JMLs. orcarun runs ORCA's own tools with it (and omf2bin places
// the VM with it); a2min launches a program with it, as GS/OS does
// (--run-app). One copy, so what a2min loads is what orcarun was checked on.
//
// Host gives the emulated memory and the way out, as static members:
//   r8 r16 r32 (uint32_t)  w8 w16 w24 (uint32_t, value)   24-bit addresses
//   fatal(fmt, ...)        reports and does not return
//   user_id                the program's user ID, for its jump table
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace omf {

struct Segment {
    uint32_t file_off = 0, bytecnt = 0, resspc = 0, length = 0;
    uint32_t banksize = 0, org = 0, align = 0, entry = 0, body = 0;
    uint16_t kind = 0, segnum = 0; int version = 0; uint8_t lablen = 0, numlen = 0;
    std::string loadname, segname;
    bool express = false;
    uint32_t base = 0;              // where it was loaded
};

inline uint32_t le32(const std::vector<uint8_t> &d, size_t o) { return d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | (static_cast<uint32_t>(d[o + 3]) << 24); }
inline uint16_t le16(const std::vector<uint8_t> &d, size_t o) { return static_cast<uint16_t>(d[o] | (d[o + 1] << 8)); }

template <class Host>
std::vector<Segment> parse(const std::vector<uint8_t> &d, const std::string &what) {
    std::vector<Segment> segs;
    size_t off = 0;
    while (off + 0x30 <= d.size()) {
        Segment s;
        s.file_off = static_cast<uint32_t>(off);
        s.bytecnt = le32(d, off + 0x00);
        s.resspc  = le32(d, off + 0x04);
        s.length  = le32(d, off + 0x08);
        const uint8_t kind1 = d[off + 0x0C];
        s.lablen  = d[off + 0x0D];
        s.numlen  = d[off + 0x0E];
        s.version = d[off + 0x0F];
        s.banksize = le32(d, off + 0x10);
        const uint16_t kind2 = le16(d, off + 0x14);
        s.org   = le32(d, off + 0x18);
        s.align = le32(d, off + 0x1C);
        const uint8_t numsex = d[off + 0x20];
        s.segnum = le16(d, off + 0x22);
        s.entry  = le32(d, off + 0x24);
        const uint16_t nam_disp = le16(d, off + 0x28);
        const uint16_t bod_disp = le16(d, off + 0x2A);
        if (s.version == 2) s.kind = kind2;
        else if (s.version == 1) s.kind = static_cast<uint16_t>(((kind1 & 0xE0) << 8) | (kind1 & 0x1F));
        else Host::fatal("%s: OMF version %d at offset %zu is not supported", what.c_str(), s.version, off);
        if (numsex != 0 || s.numlen != 4) Host::fatal("%s: foreign OMF (numsex %d, numlen %d)", what.c_str(), numsex, s.numlen);
        if (s.bytecnt == 0) Host::fatal("%s: zero-length segment at offset %zu", what.c_str(), off);
        size_t p = off + nam_disp;
        s.loadname.assign(reinterpret_cast<const char *>(&d[p]), 10); p += 10;
        size_t nlen = s.lablen;
        if (nlen == 0) { nlen = d[p]; ++p; }
        s.segname.assign(reinterpret_cast<const char *>(&d[p]), nlen);
        s.body = static_cast<uint32_t>(off + bod_disp);
        {
            std::string n = s.segname;
            for (char &c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            while (!n.empty() && n.back() == ' ') n.pop_back();
            s.express = (n == "~expressload" || n == "expressload") && (s.kind & 0x1F) == 0x01;
        }
        segs.push_back(s);
        // v1 non-library files count blocks of 512; v2 counts bytes.
        const size_t adv = (s.version == 1) ? s.bytecnt * 512 : s.bytecnt;
        off += adv;
    }
    return segs;
}

struct Reloc { uint32_t seg_index; uint8_t width; int8_t shift; uint32_t off; uint32_t rel; int target_segnum; /* -1 = self */ };

struct Loaded {
    std::vector<Segment> segs;
    uint32_t entry = 0;
    uint32_t dp_addr = 0, dp_size = 0;
};

// Place every non-ExpressLoad segment, fill it from its records, collect relocations,
// apply them, then turn jump-table entries into JMLs.
// `place(segment, size, dpstack)` chooses each segment's address: the Memory
// Manager for a launched program (orcarun's, a2min --run-app), a bump pointer
// for omf2bin.
template <class Host, class Placer>
Loaded load(const std::vector<uint8_t> &d, const std::string &what, Placer place) {
    Loaded L;
    L.segs = parse<Host>(d, what);
    std::map<int, size_t> by_num;
    for (size_t i = 0; i < L.segs.size(); ++i) {
        Segment &s = L.segs[i];
        if (s.express) continue;
        if (by_num.count(s.segnum)) Host::fatal("%s: duplicate segment number %d", what.c_str(), s.segnum);
        by_num[s.segnum] = i;
        const uint32_t k = s.kind & 0x1F;
        const bool dpstack = (k == 0x12);
        uint32_t alloc = std::max<uint32_t>(s.length, 1);
        if (s.org != 0) Host::fatal("%s: segment %d '%s' has ORG $%06X; absolute segments are not supported",
                              what.c_str(), s.segnum, s.segname.c_str(), s.org);
        if (s.length > 0x10000 && s.banksize == 0x10000)
            Host::fatal("%s: segment '%s' is %u bytes but must not cross a bank", what.c_str(), s.segname.c_str(), s.length);
        s.base = place(s, alloc, dpstack);
        if (dpstack) { L.dp_addr = s.base; L.dp_size = s.length; }
    }
    // records
    std::vector<Reloc> relocs;
    for (size_t i = 0; i < L.segs.size(); ++i) {
        const Segment &s = L.segs[i];
        if (s.express) continue;
        const uint32_t k = s.kind & 0x1F;
        size_t p = s.body;
        uint32_t pc = 0;
        const size_t end = s.file_off + ((s.version == 1) ? s.bytecnt * 512 : s.bytecnt);
        for (;;) {
            if (p >= d.size() || p >= end) Host::fatal("%s: segment '%s' runs off the end of the file", what.c_str(), s.segname.c_str());
            const uint8_t op = d[p];
            if (op == 0x00) break;                                  // END
            if (op >= 0x01 && op <= 0xDF) {                         // CONST
                if (pc + op > s.length) Host::fatal("%s: '%s' CONST overflows the segment", what.c_str(), s.segname.c_str());
                for (uint32_t j = 0; j < op; ++j) Host::w8(s.base + pc + j, d[p + 1 + j]);
                pc += op; p += 1 + op;
            } else if (op == 0xF2) {                                // LCONST
                const uint32_t n = le32(d, p + 1);
                if (pc + n > s.length) Host::fatal("%s: '%s' LCONST overflows the segment (%u + %u > %u)", what.c_str(), s.segname.c_str(), pc, n, s.length);
                for (uint32_t j = 0; j < n; ++j) Host::w8(s.base + pc + j, d[p + 5 + j]);
                pc += n; p += 5 + n;
            } else if (op == 0xF1) {                                // DS
                const uint32_t n = le32(d, p + 1);
                pc += n; p += 5;
            } else if (op == 0xE0) {                                // ALIGN: pad to the boundary
                const uint32_t n = le32(d, p + 1);
                if (n) pc = (pc + n - 1) / n * n;
                p += 5;
            } else if (op == 0xE2) {                                // RELOC
                relocs.push_back({static_cast<uint32_t>(i), d[p + 1], static_cast<int8_t>(d[p + 2]), le32(d, p + 3), le32(d, p + 7), -1});
                p += 11;
            } else if (op == 0xF5) {                                // cRELOC
                relocs.push_back({static_cast<uint32_t>(i), d[p + 1], static_cast<int8_t>(d[p + 2]), le16(d, p + 3), le16(d, p + 5), -1});
                p += 7;
            } else if (op == 0xE3) {                                // INTERSEG
                const uint16_t file = le16(d, p + 7), seg = le16(d, p + 9);
                if (file != 1) Host::fatal("%s: INTERSEG to load file %d (run-time libraries are not supported)", what.c_str(), file);
                relocs.push_back({static_cast<uint32_t>(i), d[p + 1], static_cast<int8_t>(d[p + 2]), le32(d, p + 3), le32(d, p + 11), seg});
                p += 15;
            } else if (op == 0xF6) {                                // cINTERSEG
                relocs.push_back({static_cast<uint32_t>(i), d[p + 1], static_cast<int8_t>(d[p + 2]), le16(d, p + 3), le16(d, p + 6), d[p + 5]});
                p += 8;
            } else if (op == 0xF7) {                                // SUPER
                const uint32_t n = le32(d, p + 1);
                const uint8_t type = d[p + 5];
                size_t q = p + 6; long remaining = static_cast<long>(n) - 1;
                uint8_t width; int8_t shift = 0; int seg = -1; bool seg_in_data = false;
                if (type == 0) { width = 2; }
                else if (type == 1) { width = 3; }
                else if (type >= 2 && type <= 13) { width = 3; seg_in_data = true; if (type != 2) Host::fatal("%s: SUPER INTERSEG to load file %d", what.c_str(), type - 1); }
                else if (type >= 14 && type <= 25) { width = 2; seg = type - 13; }
                else if (type >= 26 && type <= 37) { width = 2; shift = -16; seg = type - 25; }
                else Host::fatal("%s: SUPER record type %d", what.c_str(), type);
                uint32_t page = 0;
                while (remaining > 0) {
                    const uint8_t cnt = d[q++]; --remaining;
                    if (cnt & 0x80) { page += (cnt & 0x7F); continue; }
                    for (int j = 0; j <= cnt; ++j) {
                        const uint8_t lo = d[q++]; --remaining;
                        const uint32_t at = page * 256 + lo;
                        const uint32_t rel = Host::r16(s.base + at);
                        const int tseg = seg_in_data ? Host::r8(s.base + at + 2) : seg;
                        relocs.push_back({static_cast<uint32_t>(i), width, shift, at, rel, tseg});
                    }
                    ++page;
                }
                if (remaining < 0) Host::fatal("%s: SUPER record overran its length", what.c_str());
                p += 5 + n;
            } else {
                Host::fatal("%s: record $%02X in segment '%s' -- an object-file record in a load file?", what.c_str(), op, s.segname.c_str());
            }
        }
        (void)k;
    }
    // apply
    for (const Reloc &r : relocs) {
        const Segment &s = L.segs[r.seg_index];
        uint32_t base;
        if (r.target_segnum < 0) base = s.base;
        else {
            auto it = by_num.find(r.target_segnum);
            if (it == by_num.end()) Host::fatal("%s: relocation to missing segment %d", what.c_str(), r.target_segnum);
            base = L.segs[it->second].base;
        }
        uint32_t v = base + r.rel;
        if (r.shift > 0) v <<= r.shift; else if (r.shift < 0) v >>= -r.shift;
        if (r.off + r.width > std::max<uint32_t>(s.length, 1)) Host::fatal("%s: relocation outside segment '%s'", what.c_str(), s.segname.c_str());
        for (int j = 0; j < r.width; ++j) Host::w8(s.base + r.off + j, static_cast<uint8_t>(v >> (8 * j)));
    }
    // jump tables: every entry becomes a JML to its (now loaded) target
    for (const Segment &s : L.segs) {
        if (s.express || (s.kind & 0x1F) != 0x02) continue;
        uint32_t start = 8;
        if ((s.length - 8) % 14 != 0 || Host::r8(s.base + 8 + 10) != 0x22) {
            if (s.length % 14 == 0 && Host::r8(s.base + 10) == 0x22) start = 0;
            else Host::fatal("%s: jump table segment '%s' (%u bytes) has an unexpected layout", what.c_str(), s.segname.c_str(), s.length);
        }
        for (uint32_t e = start; e + 14 <= s.length; e += 14) {
            const uint32_t at = s.base + e;
            if (Host::r8(at + 10) != 0x22) Host::fatal("%s: jump table entry at +%u is not a JSL", what.c_str(), e);
            const uint16_t file = Host::r16(at + 2), seg = Host::r16(at + 4);
            const uint32_t off = Host::r32(at + 6);
            if (file != 1) Host::fatal("%s: jump table entry to load file %d", what.c_str(), file);
            auto it = by_num.find(seg);
            if (it == by_num.end()) Host::fatal("%s: jump table entry to missing segment %d", what.c_str(), seg);
            Host::w16(at, Host::user_id);
            Host::w8(at + 10, 0x5C);
            Host::w24(at + 11, L.segs[it->second].base + off);
        }
    }
    // entry: the first code segment
    bool have_entry = false;
    for (const Segment &s : L.segs) {
        if (s.express || (s.kind & 0x1F) != 0x00) continue;
        L.entry = s.base + s.entry; have_entry = true; break;
    }
    if (!have_entry) Host::fatal("%s: no code segment", what.c_str());
    return L;
}

// The ORCA linker's `+S` symbol table gives each symbol as (offset, segment
// number); only the Loader knows where each segment landed. The table's text
// and each segment's base in, (address, name) out, sorted -- for omf2bin's
// map and a2min's profiler (A2MIN_SYMBOLS). Empty if it names none.
inline std::vector<std::pair<uint32_t, std::string>>
symbols(const std::string &table, const std::map<uint16_t, uint32_t> &segbase) {
    std::istringstream in(table);
    std::vector<std::pair<uint32_t, std::string>> syms;
    std::string line;
    bool inside = false;
    while (std::getline(in, line)) {
        if (line.find("Global symbol table") != std::string::npos) { inside = true; continue; }
        if (!inside) continue;
        // Two entries per line: OFFSET G|P SEG 00 NAME
        std::istringstream ls(line);
        std::string off, gp, seg, zero, name;
        while (ls >> off >> gp >> seg >> zero >> name) {
            // Only real entries: the table is followed by prose ("There are 2
            // segments, for a length of ...") that would otherwise parse.
            if (off.size() != 8 || off.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos ||
                (gp != "G" && gp != "P")) break;
            const auto it = segbase.find(static_cast<uint16_t>(std::strtoul(seg.c_str(), nullptr, 16)));
            if (it == segbase.end()) continue;              // a segment the Loader did not place
            syms.emplace_back(it->second + static_cast<uint32_t>(std::strtoul(off.c_str(), nullptr, 16)), name);
        }
    }
    std::sort(syms.begin(), syms.end());
    return syms;
}

}  // namespace omf
