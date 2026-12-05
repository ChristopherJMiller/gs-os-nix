// gsos_mem.h -- the Memory Manager orcarun and a2min share (plan 2,
// docs/superpowers/plans/2026-12-04-emulated-iigs-2-vm-as-gsos-app.md, Task 2).
//
// Blocks are tracked host-side; the handle records live in the emulated RAM so
// that `lda [h]` works, 20 bytes each: the block's address, its attributes, the
// owner's user ID and its size. Attributes, as the toolbox's: $8000 locked,
// $4000 fixed, $0300 purge level, $0010 may not cross a bank, $0008 no special
// memory, $0004 page aligned, $0002 fixed address, $0001 fixed bank.
//
// First fit, from the bottom of the pool; a block never straddles a bank when
// it is 64 KB or less (the IIgs's own rule for a fixed block). It was orcarun's
// own class until plan 2 gave a2min the same one: the VM asks it for its
// regions and its C stack, and a2min must answer as orcarun (and GS/OS) would.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

namespace gsmem {

struct Block { uint32_t addr = 0, size = 0; uint16_t attr = 0, uid = 0; uint32_t handle = 0; };

// Where the Memory Manager may grant: bank 0 for `attrBank` at $00xxxx, the
// general pool for the rest, and the handle records' area.
struct Pool {
    uint32_t bank0_lo, bank0_hi;
    uint32_t gen_lo, gen_hi;
    uint32_t handle_area, handle_end;
};

class MemMgr {
public:
    using Fatal = void (*)(const char *msg, uint32_t value);

    MemMgr(std::vector<uint8_t> &ram, const Pool &pool, Fatal fatal)
        : ram_(ram), pool(pool), next_handle(pool.handle_area), fatal_(fatal) {}

    std::vector<uint8_t> &ram_;
    Pool pool;
    std::map<uint32_t, Block> blocks;       // by address
    std::vector<uint32_t> free_handles;
    uint32_t next_handle;
    // Called with each block as it is granted (true) and given back (false):
    // a2min's ownership map.
    void (*on_change)(const Block &, bool granted) = nullptr;
    // Grant from the top of the range down (a2min's A2MIN_MM_TOP): the same
    // program, its regions in other banks.
    bool top_down = false;

    uint32_t new_handle_record() {
        uint32_t h;
        if (!free_handles.empty()) { h = free_handles.back(); free_handles.pop_back(); }
        else {
            if (next_handle + 20 > pool.handle_end) fail("out of handle records at $%06X", next_handle);
            h = next_handle; next_handle += 20;
        }
        for (int i = 0; i < 20; ++i) w8(h + i, 0);
        return h;
    }

    // Find room for `size` bytes under the constraints; 0 if none.
    uint32_t find_room(uint32_t size, uint32_t lo, uint32_t hi, bool page, bool nocross) {
        uint32_t cand = lo;
        auto it = blocks.lower_bound(lo);
        // a block that starts under lo and runs into it
        if (it != blocks.begin()) {
            auto pv = std::prev(it);
            const uint32_t end = pv->first + std::max<uint32_t>(1, pv->second.size);
            if (end > cand) cand = end;
        }
        for (;;) {
            uint32_t start = cand;
            if (page) start = (start + 0xFF) & ~0xFFu;
            if (nocross && size <= 0x10000 && ((start >> 16) != ((start + size - 1) >> 16)))
                start = (start + 0x10000) & ~0xFFFFu;
            const uint32_t limit = (it == blocks.end() || it->first >= hi) ? hi : it->first;
            if (start + size <= limit && start >= cand) return start;
            if (it == blocks.end() || it->first >= hi) return 0;
            cand = std::max(cand, it->first + std::max<uint32_t>(1, it->second.size));
            ++it;
        }
    }

    // The same, from the top down: the highest place in [lo, hi) that fits.
    uint32_t find_room_top(uint32_t size, uint32_t lo, uint32_t hi, bool page, bool nocross) {
        std::vector<std::pair<uint32_t, uint32_t>> gaps;       // free runs, low to high
        uint32_t cand = lo;
        for (auto it = blocks.begin(); it != blocks.end(); ++it) {
            const uint32_t s = it->first, e = s + std::max<uint32_t>(1, it->second.size);
            if (e <= lo || s >= hi) continue;
            if (s > cand) gaps.push_back({cand, s});
            cand = std::max(cand, e);
        }
        if (cand < hi) gaps.push_back({cand, hi});
        for (auto g = gaps.rbegin(); g != gaps.rend(); ++g) {
            if (g->second - g->first < size) continue;
            uint32_t start = g->second - size;
            if (page) start &= ~0xFFu;
            if (nocross && size <= 0x10000 && ((start >> 16) != ((start + size - 1) >> 16))) {
                start = ((start + size - 1) & ~0xFFFFu) - size;
                if (page) start &= ~0xFFu;
            }
            if (start >= g->first && start + size <= g->second) return start;
        }
        return 0;
    }

    // A block the system already holds (the program the Loader placed, the
    // stack it gave): no room is searched for, and it is nobody's to dispose.
    void reserve(uint32_t addr, uint32_t size, uint16_t uid, uint16_t attr) {
        Block b; b.addr = addr; b.size = size; b.attr = attr; b.uid = uid;
        b.handle = new_handle_record();
        record(b);
    }

    // NewHandle. Returns the handle, or 0 with err set.
    uint32_t alloc(uint32_t size, uint16_t uid, uint16_t attr, uint32_t loc, uint16_t &err) {
        err = 0;
        const bool page = attr & 0x0004, nocross = (attr & 0x0010) || size <= 0x10000;
        uint32_t lo = pool.gen_lo, hi = pool.gen_hi;
        if (attr & 0x0002) {                        // fixed address
            lo = loc; hi = loc + size;
        } else if (attr & 0x0001) {                 // fixed bank
            const uint32_t b = (loc >> 16) & 0xFF;
            if (b == 0) { lo = pool.bank0_lo; hi = pool.bank0_hi; }
            else { lo = b << 16; hi = (b << 16) + 0x10000; }
        }
        const uint32_t sz = size ? size : 1;
        const uint32_t addr = top_down ? find_room_top(sz, lo, hi, page, nocross)
                                       : find_room(sz, lo, hi, page, nocross);
        if (addr == 0) { err = 0x0201; return 0; }  // memErr: out of memory
        Block b; b.addr = addr; b.size = size; b.attr = attr; b.uid = uid;
        b.handle = new_handle_record();
        record(b);
        return b.handle;
    }

    Block *find_by_handle(uint32_t h) {
        if (h < pool.handle_area || h >= next_handle || ((h - pool.handle_area) % 20) != 0) return nullptr;
        const uint32_t addr = r32(h);
        auto it = blocks.find(addr);
        if (it == blocks.end() || it->second.handle != h) return nullptr;
        return &it->second;
    }

    Block *find_by_addr(uint32_t a) {
        auto it = blocks.upper_bound(a);
        if (it == blocks.begin()) return nullptr;
        --it;
        if (a >= it->second.addr && a < it->second.addr + std::max<uint32_t>(1, it->second.size)) return &it->second;
        return nullptr;
    }

    void dispose(uint32_t h) {
        Block *b = find_by_handle(h);
        if (!b) fail("DisposeHandle: $%06X is not a live handle", h);
        const Block gone = *b;
        free_handles.push_back(h);
        for (int i = 0; i < 20; ++i) w8(h + i, 0);
        blocks.erase(gone.addr);
        if (on_change) on_change(gone, false);
    }

    void dispose_all(uint16_t uid) {
        std::vector<uint32_t> hs;
        for (auto &kv : blocks) if (kv.second.uid == uid) hs.push_back(kv.second.handle);
        for (uint32_t h : hs) dispose(h);
    }

    // SetHandleSize: grow in place when possible, else move (the record's pointer
    // changes, which is what double indirection is for).
    uint16_t resize(uint32_t h, uint32_t nsize) {
        Block *b = find_by_handle(h);
        if (!b) fail("SetHandleSize: $%06X is not a live handle", h);
        if (nsize <= b->size) { set_size(*b, nsize); return 0; }
        auto it = blocks.find(b->addr);
        auto nx = std::next(it);
        const uint32_t limit = (nx == blocks.end()) ? static_cast<uint32_t>(ram_.size()) : nx->first;
        const bool cross_ok = !((b->attr & 0x0010) || nsize <= 0x10000) ||
                              ((b->addr >> 16) == ((b->addr + nsize - 1) >> 16));
        if (b->addr + nsize <= limit && cross_ok && b->addr + nsize <= (b->addr < 0x10000 ? pool.bank0_hi : pool.gen_hi)) {
            set_size(*b, nsize); return 0;
        }
        if (b->attr & 0xC000) return 0x0204;        // locked or fixed: cannot move (lockErr)
        const bool page = b->attr & 0x0004;
        const uint32_t lo = b->addr < 0x10000 ? pool.bank0_lo : pool.gen_lo,
                       hi = b->addr < 0x10000 ? pool.bank0_hi : pool.gen_hi;
        Block old = *b;
        blocks.erase(old.addr);
        if (on_change) on_change(old, false);
        const uint32_t naddr = find_room(nsize, lo, hi, page, true);
        if (naddr == 0) { record(old); return 0x0201; }
        for (uint32_t i = 0; i < old.size; ++i) w8(naddr + i, ram_[old.addr + i]);
        old.addr = naddr; old.size = nsize;
        record(old);
        return 0;
    }

    // The largest free run in the general pool (MaxBlock; FreeMem reports it too).
    uint32_t max_block() {
        uint32_t best = 0, cand = pool.gen_lo;
        for (auto it = blocks.lower_bound(pool.gen_lo); ; ++it) {
            const uint32_t limit = (it == blocks.end() || it->first >= pool.gen_hi) ? pool.gen_hi : it->first;
            if (limit > cand) best = std::max(best, limit - cand);
            if (it == blocks.end() || it->first >= pool.gen_hi) break;
            cand = it->first + it->second.size;
        }
        return best;
    }

private:
    Fatal fatal_;

    [[noreturn]] void fail(const char *msg, uint32_t v) { fatal_(msg, v); std::abort(); }
    void w8(uint32_t a, uint8_t v) { ram_[a & 0xFFFFFF] = v; }
    void w16(uint32_t a, uint16_t v) { w8(a, v & 0xFF); w8(a + 1, v >> 8); }
    void w32(uint32_t a, uint32_t v) { w16(a, v & 0xFFFF); w16(a + 2, v >> 16); }
    uint32_t r32(uint32_t a) {
        return ram_[a & 0xFFFFFF] | (ram_[(a + 1) & 0xFFFFFF] << 8) | (ram_[(a + 2) & 0xFFFFFF] << 16) |
               (static_cast<uint32_t>(ram_[(a + 3) & 0xFFFFFF]) << 24);
    }
    void record(const Block &b) {
        w32(b.handle, b.addr); w16(b.handle + 4, b.attr); w16(b.handle + 6, b.uid); w32(b.handle + 8, b.size);
        blocks[b.addr] = b;
        if (on_change) on_change(b, true);
    }
    void set_size(Block &b, uint32_t nsize) {
        if (on_change) on_change(b, false);
        b.size = nsize; w32(b.handle + 8, nsize);
        if (on_change) on_change(b, true);
    }
};

}  // namespace gsmem
