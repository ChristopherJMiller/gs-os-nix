/* data.c -- allocation, the stacks, strings, lists, attribute sets, equality
 * and deep force. Translated from target/vm/data.s and equal.s.
 */
#pragma noroot
#pragma optimize 1

#include "vm.h"

segment "core";

obj_t *vstack[VSTACK_N];
uint16_t vsp;
obj_t *rstack[RSTACK_N];
uint16_t rsp;
uint16_t nfree, gc_water;

/* --- the nursery: bump allocation ---------------------------------------------------- */
obj_t *alloc(uint16_t size)
{
    obj_t *o;
    if (size > (uint16_t)(NURSERY_END - nfree)) nomem();
    o = YOUNG_PTR(nfree);
    nfree += size;
    return o;
}

obj_t *new_int(int64_t v)
{
    obj_t *o;
    ALLOC(o, 12);
    SET_HDR(o, T_INT, 0);
    INTVAL(o) = v;
    return o;
}

obj_t *str_alloc(uint16_t len)
{
    uint16_t r = round4(len);
    obj_t *o;
    if (r < len) nomem();                       /* wrapped: too long for a bank */
    o = alloc(r + 8);
    SET_HDR(o, T_STRING, len);
    if (r) *(uint32_t *)(PAYLOAD(o) + r - 4) = 0;   /* the pad bytes are zero */
    STRCTX(o, len) = 0;
    return o;
}

/* A PATH of len bytes (HEAP.md): header, the bytes zero-padded, and no context
 * word -- a path is not a string until it is coerced, which copies it to the
 * store (L6). At least 8 bytes, like every object. */
obj_t *path_alloc(uint16_t len)
{
    uint16_t r = round4(len);
    obj_t *o;
    if (r < len) nomem();
    o = alloc(r ? r + 4 : 8);
    SET_HDR(o, T_PATH, len);
    if (r) *(uint32_t *)(PAYLOAD(o) + r - 4) = 0;
    return o;
}

/* canonPath(a ++ b) as a new PATH: Nix's `path + string` and `path + path`
 * (the second path's text is appended as it is: /bin + /bin is /bin/bin).
 * Components that are empty or `.` are dropped, `..` removes the one before it
 * (and stops at the root), and there is no trailing slash except on `/`
 * itself: /bin + "/" is /bin, /foo/bar + "/../xyzzy/." is /foo/xyzzy. The
 * generator does the same to literals (tools/nbc front.rs canon_path).
 *
 * a and b may be views; nothing here collects. The caller has reserved room
 * for the longest result, na + nb + 1 bytes, and the slack is given back. */
obj_t *path_join(const char *a, uint16_t na, const char *b, uint16_t nb)
{
    uint16_t n = na + nb, i = 0, j, w = 0, start, len, size;
    obj_t *o = path_alloc(n + 1);
    char *d = STRBYTES(o);
#define PCH(k) ((k) < na ? a[k] : b[(k) - na])
    while (i < n) {
        while (i < n && PCH(i) == '/') ++i;
        if (i >= n) break;
        start = i;
        while (i < n && PCH(i) != '/') ++i;
        len = i - start;
        if (len == 1 && PCH(start) == '.') continue;
        if (len == 2 && PCH(start) == '.' && PCH(start + 1) == '.') {
            while (w > 0 && d[--w] != '/') ;           /* drop the last component */
            continue;
        }
        d[w++] = '/';
        for (j = start; j < i; ++j) d[w++] = PCH(j);
    }
#undef PCH
    if (w == 0) d[w++] = '/';
    size = obj_size(o);                                 /* as allocated, for n + 1 */
    SET_HDR(o, T_PATH, w);
    for (j = w; j < round4(w); ++j) d[j] = 0;           /* zero padding, as path_alloc */
    if ((uint16_t)(LOW16(o) + size) == nfree) nfree = LOW16(o) + obj_size(o);   /* give back the slack */
    return o;
}

obj_t *list_alloc(uint16_t n)
{
    obj_t *o = alloc(n ? 4 + 4 * n : 8);          /* >= 8: see obj_size (gc.c) */
    SET_HDR(o, T_LIST, n);
    return o;
}

obj_t *attrs_alloc(uint16_t n)
{
    uint16_t pad = round4(n + n);
    obj_t *o = alloc(n ? 4 + 12 * n + pad : 8);   /* >= 8: see obj_size (gc.c) */
    SET_HDR(o, T_ATTRS, n);
    if (n) memset(APOS(o, n), 0, pad);            /* no positions */
    return o;
}

/* --- mature objects: the copy windows ----------------------------------------------- */
/* A mature object is read by copying it through the bus into bank 5, which is
 * used as a ring: copies are laid down one after another and dropped wholesale
 * when the ring turns over. The turnover happens at a BYTECODE BOUNDARY and
 * nowhere else, because a boundary is the one moment no view is live (the same
 * fact the collector relies on); so a view is valid for the whole instruction
 * that took it, and never longer. Within an instruction the ring only bumps
 * forward, and running out is E_NOMEM rather than a wrap onto a live view.
 * A direct-mapped table of recent copies makes the second deref of the same
 * object free -- environments and closure bodies are read again and again, and
 * the table survives until the next turnover.
 *
 * Copying the WHOLE object, rather than a fixed 256-byte window over it, is
 * what keeps every accessor written for young objects valid on the copy --
 * including the three columns of a large set. WINDOW_MAX is the price: an
 * object too big to view at all is E_NOMEM. */
#define WIN_PTR(off) ((obj_t *)(YOUNG_TAG | WINDOW_BASE | (uint32_t)(uint16_t)(off)))
#define NWIN 64
/* Two ways per set, LRU within the set (D12's rule for the card's cache holds
 * here too: associativity matters more than policy for pointer chasing). It was
 * direct-mapped, and foldl' over a promoted list re-copied two 12-byte objects
 * ~800 times each -- both were needed every iteration and both hash to slot 29,
 * so each evicted the other (a2min A2MIN_BUSLOG). 8 bytes an entry, not 6, so
 * indexing is shifts rather than a multiply. 1 KB of bank 0. */
static struct win { obj_t *card; uint16_t off, pad; } wins[NWIN][2];
static uint8_t win_lru[NWIN];   /* the way each set fills next */
uint16_t win_ring;              /* the bump pointer; the dispatch loop reads it */

/* Drop every copy and start the ring again. Only ever called where no view is
 * live -- at a bytecode boundary (windows_maybe in run()), or between the
 * strings a primop reads one at a time (DERIVATION.md "Views") -- which is
 * what makes reusing the bytes safe. */
void windows_turnover(void)
{
    ++ST_TURNOVER;
    memset(wins, 0, sizeof wins);
    win_ring = 0;
}

/* p's copy in set h: its window offset (a hit makes the other way the next
 * victim), or WIN_NONE. A macro: the hit path is the hot one. */
#define WIN_NONE 0xFFFFU
#define win_find(p, h) \
    (wins[h][0].card == (p) ? (win_lru[h] = 1, wins[h][0].off) : \
     wins[h][1].card == (p) ? (win_lru[h] = 0, wins[h][1].off) : WIN_NONE)

/* ((a >> 2) ^ (a >> 8)) & 63, from the bytes: bits 0-5 of a >> 2 are bits
 * 2-7 of byte 0, and bits 0-5 of a >> 8 are bits 0-5 of byte 1. The same
 * slot, without two ~LSHR4 calls -- which made this ~4% of a promoting
 * program's cycles (vm.h BYTE_OF) -- and a macro, because the call cost
 * more than the XOR (~100 cycles; ORCA/C does not inline). p: an lvalue. */
#define win_slot(p) ((uint16_t)(((uint16_t)BYTE_OF(p, 0) >> 2) ^ BYTE_OF(p, 1)) & (NWIN - 1))   /* unsigned: an int's >> is ~SSHIFTRIGHT, a call */

void windows_invalidate(obj_t *p)
{
    uint16_t h = win_slot(p);
    if (wins[h][0].card == p) wins[h][0].card = 0;
    if (wins[h][1].card == p) wins[h][1].card = 0;
}

/* A copy of mature p into the ring, cached in set h (deref has looked there).
 * Its header goes in *hd. One too big to view is E_NOMEM -- or, if big_ok, 0,
 * with the header alone read: what a reader that needs only the tag or the
 * count of a long list gets (HEAP.md "Long lists"). One function, as it was:
 * splitting the copy out cost a call a view (a2min's profile, foldl-strict). */
static obj_t *mature_view(obj_t *p, uint16_t h, obj_t *hd, uint8_t big_ok)
{
    uint16_t size, k;
    obj_t *w;
    card_read_at(PBITS(p), hd, 4);
    size = obj_size(hd);
    if (size > WINDOW_MAX) { if (big_ok) return 0; nomem(); }
    /* The ring never wraps here: it is turned over at bytecode boundaries only,
     * which leaves every instruction WINDOW_RING - WINDOW_FLOOR to spend. An
     * instruction that wants more is E_NOMEM -- loud -- rather than wrapping
     * onto a view it is still holding, which would answer wrongly in silence. */
    if ((uint16_t)(win_ring + size) > WINDOW_RING) nomem();
    ++ST_VIEWS;
    ST_VIEW_BYTES += size;
    w = WIN_PTR(win_ring);
    /* The header is already here, and the DATA port has already advanced A0
     * past it: stream the rest straight on. Re-setting A0 and reading the
     * whole object again cost 4 address writes and 4 bus reads a copy. */
    *(uint32_t *)w = *(uint32_t *)hd;
    card_read_more((uint8_t *)w + 4, size - 4);        /* obj_size >= 8 */
    k = win_lru[h];                             /* the least recently used way */
    wins[h][k].card = p;
    wins[h][k].off = win_ring;
    win_lru[h] = (uint8_t)(k ^ 1);
    win_ring += size;                           /* obj_size is always a multiple of 4 */
    return w;
}

/* p's header into *hd: young or static, in place; mature, from its window if
 * it has one, else 4 bytes from the card -- and then, if p is small enough to
 * view, the rest of it, as deref would, so the deref that usually follows (a
 * thunk forced) costs no second read. A list too long to view is never viewed:
 * its header is all anyone gets. */
void obj_hdr(obj_t *p, obj_t *hd)
{
    obj_t *v = deref_or_hdr(p, hd);
    if (v) *(uint32_t *)hd = *(uint32_t *)v;
}

/* deref, except that a mature object too big to view is not E_NOMEM: 0, with
 * its header in *hd. A thunk's update needs the view of what it copies -- 12
 * bytes or fewer -- and only the tag of anything else. */
obj_t *deref_or_hdr(obj_t *p, obj_t *hd)
{
    uint16_t h, k;
    if (IS_RAM(p)) return p;
    if (p == 0) badnbc();
    h = win_slot(p);
    if ((k = win_find(p, h)) != WIN_NONE) return WIN_PTR(k);
    return mature_view(p, h, hd, 1);
}

/* deref, except that a LIST too long to view gives its header, in *hd, which
 * is what is returned: its reader takes the tag and the count from it and the
 * elements a list_elem at a time (HEAP.md "Long lists"). Anything else too
 * big to view is still E_NOMEM, so a reader not yet fixed fails loudly rather
 * than reading a header as a view. */
obj_t *deref_or_list_hdr(obj_t *p, obj_t *hd)
{
    obj_t *v = deref_or_hdr(p, hd);
    if (v) return v;
    if (hd->tag != T_LIST) nomem();
    return hd;
}

/* k elements of src, from index `from`, into the fresh young list dst at `at`.
 * src young or mature, of any length: in place, from its window, or off the
 * card in one burst. dst is fresh, so no barrier; nothing here collects. */
void list_copy(obj_t *dst, uint16_t at, obj_t *src, uint16_t from, uint16_t k)
{
    uint16_t h, w;
    if (k == 0) return;
    if (IS_RAM(src)) { memcpy(ELEMS(dst) + at, ELEMS(src) + from, 4 * k); return; }
    h = win_slot(src);
    if ((w = win_find(src, h)) != WIN_NONE) { memcpy(ELEMS(dst) + at, ELEMS(WIN_PTR(w)) + from, 4 * k); return; }
    card_read_at(PBITS(src) + (uint16_t)(4 + 4 * from), ELEMS(dst) + at, 4 * k);   /* from < 16K: fits */
}

/* A list whose slots a collection may trace before they are filled: both
 * collectors pass a null through (gc.c evac; the card's EVAC). */
obj_t *list_alloc_null(uint16_t n)
{
    obj_t *o = list_alloc(n);
    memset(ELEMS(o), 0, 4 * n);
    return o;
}

/* The list may have been promoted since it was made, so through the barrier;
 * it is re-read from the root stack, since store_field may collect. */
void list_put(uint16_t r, uint16_t i, obj_t *v)
{
    store_field(rstack[r], (uint16_t)(4 + 4 * i), v);   /* i < 16K: fits */
}

/* p's tag, for OBJ_TAG's mature case: deref's own path -- the window if it has
 * one, else mature_view -- so as cheap as the deref it replaced (a2min's
 * profile: through obj_hdr it was three calls, 4M cycles of tail-calls' 49M) */
uint8_t obj_tag(obj_t *p)
{
    uint16_t h, k;
    obj_t hd, *v;
    if (p == 0) badnbc();
    h = win_slot(p);
    if ((k = win_find(p, h)) != WIN_NONE) return WIN_PTR(k)->tag;
    v = mature_view(p, h, &hd, 1);
    return v ? v->tag : hd.tag;
}

/* Element i of a LIST that may be mature; count is its length. Young: the list
 * itself. Mature with its window still cached: the window, free. Mature, not
 * cached, and long: the ONE element, read from the card -- 5 address writes and
 * 4 reads -- instead of copying the whole list to read 4 bytes of it.
 *
 * Measured (a2min A2MIN_BUSLOG, 2026-09-24): foldl' over a 1,000-element
 * promoted list copied that list 44 times, because every ring turnover and
 * every slot collision evicts it while the primop loop calls back into Nix:
 * 176 KB of the program's 238 KB of card reads were one 4 KB list. Short lists
 * are still copied, since a copy of a few words costs about what one element
 * read does and then serves the next iterations for nothing. A count of
 * LIST_READ_MIN or more (vm.h) reads one element of a mature list of any
 * length without a view: sort_long passes it for its two lists. */
obj_t *list_elem(obj_t *l, uint16_t i, uint16_t count)
{
    uint16_t h, k;
    obj_t *e, hdr;
    if (IS_RAM(l)) return ELEMS(l)[i];
    h = win_slot(l);
    if ((k = win_find(l, h)) != WIN_NONE) return ELEMS(WIN_PTR(k))[i];
    if (count < LIST_READ_MIN) return ELEMS(mature_view(l, h, &hdr, 0))[i];
    card_read_at(PBITS(l) + (uint16_t)(4 + 4 * i), &e, 4);   /* i < 16K: the offset fits 16 bits */
    return e;
}

/* --- pointers and stacks ---------------------------------------------------------------- */
/* The window cache's hit is tested here, not in mature_view: a call saved
 * on every view that is already cached (VM.md "Speed") */
obj_t *deref(obj_t *p)
{
    uint16_t h, k;
    obj_t hdr;
    if (p == 0) badnbc();
    if (IS_RAM(p)) return p;
    h = win_slot(p);
    if ((k = win_find(p, h)) != WIN_NONE) return WIN_PTR(k);
    return mature_view(p, h, &hdr, 0);
}

/* The write barrier: a store into a mature object goes through the bus, and if
 * the value is young the field is recorded in the remembered set (gc.c), which
 * the next collection treats as a root and rewrites. O(1) per store. It used to
 * promote the value first -- a whole collection per store -- which made any
 * program that forces promoted thunks quadratic (HEAP.md "the barrier makes a
 * promoting workload quadratic"). Only a FULL set still costs a collection, with
 * the value on the stack as a root. Into a young object it is a plain store.
 * `c` is the object, not a view. */
void store_field(obj_t *c, uint16_t off, obj_t *v)
{
    if (IS_RAM(c)) { *(obj_t **)((uint8_t *)c + off) = v; return; }
    /* A collection here may be one of mature space too, which moves c: it waits
     * on the root stack (it was safe in a C local while nothing moved it) */
    if (IS_YOUNG(v) && rs_full()) { ++ST_BARRIER; rpush(c); push(v); gc_collect(); v = pop(); c = rpop(); }
    card_write_at(PBITS(c) + off, &v, 4);
    if (IS_YOUNG(v)) remember(c, off);
    windows_invalidate(c);
}

void store_byte(obj_t *c, uint16_t off, uint8_t b)
{
    if (IS_RAM(c)) { ((uint8_t *)c)[off] = b; return; }
    card_write_at(PBITS(c) + off, &b, 1);
    windows_invalidate(c);
}

obj_t *force_pop_view(obj_t **view)
{
    obj_t *o;
    force_top();
    o = pop();
    *view = deref(o);
    return o;
}

obj_t *deref_follow(obj_t *p)
{
    p = deref(p);
    while (p->tag == T_INDIRECT) { p = IND_TARGET(p); p = deref(p); }
    return p;
}

obj_t *deref_pop(void)
{
    obj_t *p = pop();
    return deref(p);
}

obj_t *deref_rpop(void)
{
    obj_t *p = rpop();
    return deref(p);
}

/* --- strings ------------------------------------------------------------------------------ */
/* djb2, as HEAP.md specifies: h = 5381; h = h * 33 + c. The card never computes
 * it; LOOKUP takes the search hash as a parameter. */
/* djb2, h = h * 33 + c, by 16-bit halves: a 32-bit shift is ~SHL4, a call,
 * and this ran one a byte of every name hashed (VM.md "Speed"). The same h. */
uint32_t hash_str(obj_t *s)
{
    uint16_t lo = 5381, hi = 0, slo, shi, n = AUX16(s), i;
    uint32_t h;
    const uint8_t *b = (const uint8_t *)STRBYTES(s);
    for (i = 0; i < n; ++i) {
        shi = (uint16_t)((hi << 5) | (lo >> 11));   /* h << 5 */
        slo = (uint16_t)(lo << 5);
        shi += hi;                                  /* + h */
        slo += lo;
        if (slo < lo) ++shi;
        lo = slo + b[i];                            /* + c */
        if (lo < slo) ++shi;
        hi = shi;
    }
    ((uint16_t *)&h)[0] = lo;
    ((uint16_t *)&h)[1] = hi;
    return h;
}

int str_eq(obj_t *a, obj_t *b)
{
    uint16_t n = AUX16(a);
    if (AUX16(b) != n) return 0;
    return memcmp(STRBYTES(a), STRBYTES(b), n) == 0;
}

int str_cmp(obj_t *a, obj_t *b)
{
    uint16_t na = AUX16(a), nb = AUX16(b), n = na < nb ? na : nb;
    int c = memcmp(STRBYTES(a), STRBYTES(b), n);
    if (c < 0) return 0;
    if (c > 0) return 2;
    if (na < nb) return 0;
    if (na > nb) return 2;
    return 1;
}

/* --- attribute sets ----------------------------------------------------------------------- */
/* Entry i of a fresh ATTRS of n entries: hash, name, value (originals). */
void attrs_put(obj_t *set, uint16_t n, uint16_t i, obj_t *name, obj_t *value)
{
    HASHES(set)[i] = hash_str(deref(name));
    ANAMES(set, n)[i] = name;
    AVALUES(set, n)[i] = value;
}

/* A linear scan of the hash column, then the name compare. */
static int scan_attr(obj_t *sv, obj_t *nv, uint32_t h, uint16_t *ix, obj_t **val)
{
    uint16_t n = AUX16(sv), i;
    for (i = 0; i < n; ++i)
        if (HASHES(sv)[i] == h && str_eq(deref(ANAMES(sv, n)[i]), nv)) {
            *ix  = i;
            *val = AVALUES(sv, n)[i];
            return 1;
        }
    return 0;
}

/* `set` is the ORIGINAL pointer, never a view; `name` a view or an original.
 * On a hit both the index and the VALUE come back. Young: a CPU hash scan
 * (HEAP.md). Mature: the card's LOOKUP, the 32-lane CAM, hands back a
 * candidate index and its value pointer, and the candidate's name is confirmed
 * against a view of the set (the set is copied into a window: confirming over
 * the bus with MEMCMP was measured dearer, CARD-ISA.md). A hash collision that
 * misled the CAM falls through to a CPU scan of that copy, so a collision can
 * never lose an attribute. */
int find_attr(obj_t *set, obj_t *name, uint16_t *ix, obj_t **val)
{
    obj_t *nv = deref(name), *sv;
    uint32_t h = hash_str(nv), vaddr;
    if (IS_MATURE(set) && !verb_off(VERB_NO_LOOKUP)) {
        uint16_t cand;
        if (!card_lookup(PBITS(set), h, &cand, &vaddr)) return 0;
        sv = deref(set);
        if (cand < AUX16(sv) && str_eq(deref(ANAMES(sv, AUX16(sv))[cand]), nv)) {
            *ix  = cand;
            *val = (obj_t *)vaddr;      /* LOOKUP already dereferenced it */
            return 1;
        }
        return scan_attr(sv, nv, h, ix, val);
    }
    return scan_attr(deref(set), nv, h, ix, val);
}

/* For the callers that only want to know whether the attribute is there. */
int has_attr(obj_t *set, obj_t *name)
{
    uint16_t ix;
    obj_t *val;
    return find_attr(set, name, &ix, &val);
}

/* --- ordering ------------------------------------------------------------------------------ */
/* Two INTs' order, from their bytes: differing signs decide it, and two of one
 * sign order as their unsigned bits -- no 64-bit signed compare, which is
 * ~SCMP8, a call (VM.md "Speed") */
static int cmp64(obj_t *a, obj_t *b)
{
    const uint8_t *x = (const uint8_t *)PAYLOAD(a), *y = (const uint8_t *)PAYLOAD(b);
    uint32_t xw, yw;
    if ((x[7] ^ y[7]) & 0x80) return x[7] & 0x80 ? 0 : 2;
    xw = ((const uint32_t *)x)[1]; yw = ((const uint32_t *)y)[1];
    if (xw != yw) return xw < yw ? 0 : 2;
    xw = ((const uint32_t *)x)[0]; yw = ((const uint32_t *)y)[0];
    if (xw != yw) return xw < yw ? 0 : 2;
    return 1;
}

/* LISTs a and b, lexicographic by element with the same ordering recursively;
 * a proper prefix is less. Nix skips equal prefixes with `==` and orders by
 * `<` only at the first difference. Runs bytecode: a and b live on RSTACK. */
static int cmp_lists(obj_t *a, obj_t *b)
{
    uint16_t base = rsp, i = 0, na, nb;
    int r;
    rpush(a); rpush(b);
    for (;;) {
        na = AUX16(deref(rstack[base]));
        nb = AUX16(deref(rstack[base + 1]));
        if (i == na) { r = (i == nb) ? 1 : 0; break; }
        if (i == nb) { r = 2; break; }
        if (!values_equal(ELEMS(deref(rstack[base]))[i], ELEMS(deref(rstack[base + 1]))[i])) {
            push(ELEMS(deref(rstack[base]))[i]);
            push(ELEMS(deref(rstack[base + 1]))[i]);
            r = cmp_values();
            break;
        }
        ++i;
    }
    rsp = base;
    return r;
}

/* Pops and forces both; 0 (a < b), 1 (equal), 2 (a > b). INTs, STRINGs by
 * bytes, or LISTs. */
int cmp_values(void)
{
    obj_t *a, *b, *ao, *bo;
    force_two_orig(&a, &b, &ao, &bo);
    if (a->tag == T_INT && b->tag == T_INT) return cmp64(a, b);           /* the usual case, first */
    if (a->tag == T_FLOAT || b->tag == T_FLOAT) return num_order(a, b);   /* as doubles; 3 unordered */
    if (a->tag != b->tag) type_err();
    switch (a->tag) {
    case T_INT:    return cmp64(a, b);
    case T_STRING: case T_PATH: return str_cmp(a, b);    /* paths order by their bytes, as Nix does */
    case T_LIST:   return cmp_lists(ao, bo);
    default:       type_err(); return 1;
    }
}

/* --- equality --------------------------------------------------------------------------- */
/* Nix's `==`: forces both; INT/BOOL/NULL by value, STRING by bytes, LIST and
 * ATTRS element-wise (recursively), functions never equal unless the same
 * object. */
int values_equal(obj_t *a, obj_t *b)
{
    uint16_t base = rsp, i, n;
    int r;
    obj_t *av, *bv;
    rpush(a);                       /* a is a root while b is forced */
    push(b); FORCE_TOP(); b = pop();
    rpush(b);                       /* b is a root while a is forced */
    push(rstack[base]); FORCE_TOP(); a = pop();
    b = rstack[base + 1];
    rsp = base;
    if (a == b) return 1;           /* the same object (originals, not views) */
    av = DEREF(a); bv = DEREF(b);
    if (av->tag == T_FLOAT || bv->tag == T_FLOAT) return num_cmp(av, bv) == 1;   /* 1 == 1.0 */
    if (av->tag != bv->tag) return 0;
    switch (av->tag) {
    case T_INT:    return INTVAL(av) == INTVAL(bv);
    case T_BOOL:   return BOOLVAL(av) == BOOLVAL(bv);
    case T_NULL:   return 1;
    case T_STRING: case T_PATH: return str_eq(av, bv);   /* a path never equals a string: tags differ */
    case T_LIST:
        n = AUX16(av);
        if (AUX16(bv) != n) return 0;
        rpush(a); rpush(b);
        r = 1;
        for (i = 0; i < n; ++i)
            if (!values_equal(ELEMS(deref(rstack[base]))[i], ELEMS(deref(rstack[base + 1]))[i])) { r = 0; break; }
        rsp = base;
        return r;
    case T_ATTRS:
        return attrs_equal(a, b);               /* prims.c, to spare bank 0 (STATUS.md) */
    default:
        return 0;
    }
}

/* --- deep force ------------------------------------------------------------------------ */
/* Force the top of the stack and, recursively, every element of a LIST and
 * every value of an ATTRS. The stack top is unchanged (its object has been
 * updated in place). A container being visited carries the mark in aux2, so a
 * cyclic structure terminates as Nix's deepSeq does. */
void deep_force_top(void)
{
    obj_t *o, hd;
    uint16_t base = rsp, n, i;
    force_top();
    obj_hdr(peek(), &hd);                       /* a list may be too long to view (HEAP.md "Long lists") */
    if (hd.tag != T_LIST && hd.tag != T_ATTRS) return;
    if (hd.aux2 & AUX_MARK) return;             /* a cycle */
    n = AUX16(&hd);
    store_byte(peek(), 3, (uint8_t)(hd.aux2 | AUX_MARK));   /* on the card too, if mature */
    rpush(peek());
    for (i = 0; i < n; ++i) {
        if (hd.tag == T_LIST) push(list_elem(rstack[base], i, n));
        else { o = deref(rstack[base]); push(AVALUES(o, n)[i]); }
        deep_force_top();
        pop();
        windows_maybe();                        /* no view held: each element's would fill the ring */
    }
    obj_hdr(rstack[base], &hd);                 /* it may have moved; its mark as it is now */
    store_byte(rstack[base], 3, (uint8_t)(hd.aux2 & ~AUX_MARK));
    rsp = base;
}
