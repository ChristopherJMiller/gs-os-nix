/* prims.c -- the primops (BYTECODE.md "Primops"). Translated from the
 * assembly VM's prims.s (git: commit 05ce616).
 *
 * PRIM id: the arguments are on the value stack, first argument deepest,
 * unforced. Each primop pops what it takes, forces what it needs and pushes one
 * value. Loops that call back into Nix (map, filter, foldl', any, all, ...)
 * keep their objects on the root stack, because do_call may collect -- and may
 * PROMOTE: a container being filled across a callback could become mature
 * mid-loop, so those loops collect their results on the value stack and build
 * the container afterwards, when nothing runs bytecode any more.
 *
 * Originals and views (vm.h deref): a value popped from the stack is stored
 * (rpush, push, a field); it is read through deref(). force_pop_view gives
 * both.
 */
#pragma noroot
#pragma optimize 15

#include "prims.h"

/* The primops are a load segment of their own: omf2bin puts it in a bank above
 * bank 0, whose 40 KB hold the interpreter core and every global (VM.md). */
segment "prims";

/* --- static strings the VM hands out ------------------------------------------------- */
/* Header (aux = length), bytes zero-padded, a null context in the zero bytes
 * that follow. Immutable. */
#define SSTR(name, text) \
    static struct { obj_t h; char s[16]; } name##_s = { { T_STRING, sizeof(text) - 1, 0, 0 }, text }

SSTR(str_int, "int");
SSTR(str_bool, "bool");
SSTR(str_null, "null");
SSTR(str_string, "string");
SSTR(str_list, "list");
SSTR(str_set, "set");
SSTR(str_lambda, "lambda");
SSTR(str_path, "path");
SSTR(str_tostring, "__toString");
SSTR(str_outpath, "outPath");
SSTR(str_one, "1");
SSTR(str_dot, ".");
SSTR(str_slash, "/");
SSTR(str_name, "name");
SSTR(str_right, "right");
SSTR(str_wrong, "wrong");
SSTR(str_space, " ");
SSTR(str_type, "type");
SSTR(str_float, "float");

obj_t *str_int, *str_bool, *str_null, *str_string, *str_list, *str_set, *str_lambda,
             *str_one, *str_dot, *str_slash, *str_name, *str_right, *str_wrong, *str_space, *str_path,
             *str_tostring, *str_outpath, *str_type, *str_float;

void prims_init(void)
{
    str_int    = STATIC_PTR(&str_int_s);
    str_bool   = STATIC_PTR(&str_bool_s);
    str_null   = STATIC_PTR(&str_null_s);
    str_string = STATIC_PTR(&str_string_s);
    str_list   = STATIC_PTR(&str_list_s);
    str_set    = STATIC_PTR(&str_set_s);
    str_lambda = STATIC_PTR(&str_lambda_s);
    str_path   = STATIC_PTR(&str_path_s);
    str_tostring = STATIC_PTR(&str_tostring_s);
    str_outpath  = STATIC_PTR(&str_outpath_s);
    str_one    = STATIC_PTR(&str_one_s);
    str_dot    = STATIC_PTR(&str_dot_s);
    str_slash  = STATIC_PTR(&str_slash_s);
    str_name   = STATIC_PTR(&str_name_s);
    str_right  = STATIC_PTR(&str_right_s);
    str_wrong  = STATIC_PTR(&str_wrong_s);
    str_space  = STATIC_PTR(&str_space_s);
    str_type   = STATIC_PTR(&str_type_s);
    str_float  = STATIC_PTR(&str_float_s);
    drv_table  = 0;
}

/* --- shared ---------------------------------------------------------------------------- */
static void push_bool(int v) { push(v ? obj_true : obj_false); }


/* Force and pop; the original in *orig, the view returned, type-checked. */
obj_t *force_pop_as(uint8_t tag, obj_t **orig)
{
    obj_t *v;
    *orig = force_pop_view(&v);
    need(v, tag);
    return v;
}

/* Force and pop a list: its count in *n, and the list itself as the stack had
 * it, young or mature -- never a view, which a mature list past WINDOW_MAX does
 * not have (HEAP.md "Long lists"). Its elements: list_elem, RELEM. */
obj_t *force_pop_list(uint16_t *n)
{
    obj_t h, *o;
    force_top();
    o = pop();
    obj_hdr(o, &h);
    need(&h, T_LIST);
    *n = AUX16(&h);
    return o;
}

/* Force and pop, for the tag alone (typeOf, the is* tests) */
static uint8_t force_pop_tag(void)
{
    obj_t *o;
    force_top();
    o = pop();
    return OBJ_TAG(o);
}

/* An INT that is an index or a length: 0..65535, else an index error. */
static uint16_t pop_index(void)
{
    obj_t *o, *v = force_pop_as(T_INT, &o);
    int64_t x = INTVAL(v);
    if (x < 0 || x > 0xFFFF) err_exit(E_INDEX);
    return (uint16_t)x;
}

static void binary_ints(obj_t **a, obj_t **b)
{
    force_two(a, b);
    need(*a, T_INT);
    need(*b, T_INT);
}

/* f x: pushes both, calls; the value is on top. Runs bytecode. */
static void call_with(obj_t *f, obj_t *x)
{
    push(f);
    push(x);
    do_call();
}


/* The n values on top of the stack become a fresh LIST. */
obj_t *list_from_stack(uint16_t n)
{
    obj_t *o;
    nursery_reserve_n(n, 4, 4);                 /* the n values are on the stack: roots */
    o = list_alloc(n);
    vsp -= n;
    memcpy(ELEMS(o), &vstack[vsp], 4 * n);
    return o;
}

/* Entry i of an ATTRS of n entries copied from src (ns entries, index j). */
void copy_entry(obj_t *dst, uint16_t n, uint16_t i, obj_t *src, uint16_t ns, uint16_t j)
{
    HASHES(dst)[i] = HASHES(src)[j];
    ANAMES(dst, n)[i] = ANAMES(src, ns)[j];
    AVALUES(dst, n)[i] = AVALUES(src, ns)[j];
    APOS(dst, n)[i] = APOS(src, ns)[j];
}

/* --- lists --------------------------------------------------------------------------- */
static void prim_length(void)
{
    uint16_t n;
    (void)force_pop_list(&n);
    push(new_int(n));
}

static void prim_head(void)
{
    uint16_t n;
    obj_t *l = force_pop_list(&n);
    if (n == 0) err_exit(E_INDEX);
    push(list_elem(l, 0, n));
}

/* Force the top in place, type-check it, and view it -- WITHOUT popping, so it
 * stays a root while the primop reserves room for what it will allocate. After
 * a reserve that collected, view it again. (force_pop_as, but for primops that
 * allocate in proportion to their argument: vm.h nursery_reserve.) */
static obj_t *view_top_as(uint8_t tag)
{
    obj_t *v;
    force_top();
    v = deref(peek());
    need(v, tag);
    return v;
}

/* view_top_as for primops that take a STRING or a PATH (dirOf, baseNameOf). */
obj_t *view_top_text(void)
{
    obj_t *v;
    force_top();
    v = deref(peek());
    if (v->tag != T_STRING && v->tag != T_PATH) type_err();
    return v;
}

static void prim_tail(void)                    /* the list stays on the stack, a root, through the reserve */
{
    obj_t h, *l, *r;
    uint16_t n;
    force_top();
    l = DEREF_OR_LIST_HDR(peek(), &h);          /* it may be too long to view (HEAP.md "Long lists") */
    need(l, T_LIST);
    n = AUX16(l);
    if (n == 0) err_exit(E_INDEX);
    nursery_reserve_n(n - 1, 4, 4);
    l = pop();
    r = list_alloc(n - 1);
    list_copy(r, 0, l, 1, n - 1);
    push(r);
}

/* The list p is, through any INDIRECT a forced thunk left (no view of the list
 * itself, which may be too long for one), and its count. p was forced. */
static obj_t *follow_list(obj_t *p, uint16_t *n)
{
    obj_t h, *v;
    for (;;) {
        v = DEREF_OR_LIST_HDR(p, &h);
        if (v->tag != T_INDIRECT) break;
        p = IND_TARGET(v);
    }
    *n = AUX16(v);
    return p;
}

/* OP_CONCAT, a ++ b. Either operand may be too long to view (HEAP.md "Long
 * lists"), so each is copied by list_copy. Here, not in run(): run() nests once
 * a call level, and two header locals in its frame cost eval-okay-deep-nesting
 * its 250 levels. */
void op_concat(void)
{
    obj_t ha, hb, *a, *b, *ao, *bo, *o;
    uint16_t n, i;
    FORCE_TOP();
    FORCE_SLOT2();                              /* operands stay rooted for the reserve */
    b = DEREF_OR_LIST_HDR(vstack[vsp - 1], &hb);
    a = DEREF_OR_LIST_HDR(vstack[vsp - 2], &ha);
    need(a, T_LIST); need(b, T_LIST);
    n = AUX16(a); i = AUX16(b);
    if ((uint16_t)(n + i) < n) nomem();
    nursery_reserve_n(n + i, 4, 4);
    bo = pop(); ao = pop();
    o = list_alloc(n + i);
    list_copy(o, 0, ao, 0, n);
    list_copy(o, n, bo, 0, i);
    push(o);
}

static void prim_elemat(void)                   /* list i */
{
    uint16_t n, i = pop_index();
    obj_t *l = force_pop_list(&n);
    if (i >= n) err_exit(E_INDEX);
    push(list_elem(l, i, n));
}

/* make_apply allocates 28 bytes (an environment of 3 and a thunk): map is
 * 32 bytes an element, genList 44 with its INT -- 13 KB for genList 300, which
 * is why these two reserve before they start (vm.h nursery_reserve). A list
 * one reservation can hold -- its whole cost in an empty nursery, the 65,504
 * bytes main.c leaves -- is made as it always was, which keeps the benchmarks'
 * lists as fast (HEAP.md "Long lists": a list that fits as today takes
 * today's path); a longer one, by list_batched. */
#define ONE_RESERVE(per)  ((NURSERY_END - 0x10U - 4U) / (per))   /* genList 1,488; map 2,046 */

/* genList's and map's lists past ONE_RESERVE (HEAP.md "Long lists",
 * step 1): the list allocated nulled and rooted, then a reserve a batch, which
 * may collect and promote the list, so each element goes in with list_put.
 * rstack[b] is f; for map (of_list), rstack[b + 1] is its input list. */
static void list_batched(uint16_t b, uint16_t n, uint8_t of_list)
{
    uint16_t at = b + 1 + of_list, i, j, k;
    obj_t *r;
    nursery_reserve_n(n, 4, 4);
    rpush(list_alloc_null(n));                  /* rstack[at] */
    for (i = 0; i < n; i += k) {
        k = (uint16_t)(n - i) < LIST_BATCH ? n - i : LIST_BATCH;
        nursery_reserve_n(k, of_list ? 28 : 40, 0);
        for (j = i; j < i + k; ++j)
            list_put(at, j, make_apply(rstack[b], of_list ? RELEM(b + 1, j, n) : new_int(j)));
    }
    r = rstack[at];
    rsp = b;
    push(r);
}

/* filter, partition, concatMap and catAttrs stage what they keep on the value
 * stack where per-element slots (1 << sh each) fit with STAGE_ROOM to spare for
 * the calls they make -- a list that fits as today takes today's path, the
 * benchmarks' among them (HEAP.md "Long lists"). A longer list, or one met on a
 * deep stack, goes into a buffer list at the input's length instead, then is
 * copied to the length kept: a list's count may not shrink in place, as the
 * card's copier goes by it. */
#define STAGE_ROOM 256
#define STAGE_FITS(n, sh)  (vsp < VSTACK_N - STAGE_ROOM && (n) <= (uint16_t)(VSTACK_N - STAGE_ROOM - vsp) >> (sh))

static void buffer_push(uint16_t n)             /* the buffer, nulled, on the root stack */
{
    nursery_reserve_n(n, 4, 4);                 /* everything live is on a stack */
    rpush(list_alloc_null(n));
}

/* The first k elements of the buffer (n long) in rstack[r], as a list of their
 * own; the reserve may promote the buffer, so it is read after. */
static obj_t *buffer_exact(uint16_t r, uint16_t n, uint16_t k)
{
    obj_t *o;
    if (k == n) return rstack[r];
    nursery_reserve_n(k, 4, 4);
    o = list_alloc(k);
    list_copy(o, 0, rstack[r], 0, k);
    return o;
}

static void prim_map(void)                      /* f list -> a list of (f x) thunks */
{
    obj_t h, *l, *f, *r;
    uint16_t n, i, b;
    force_top();
    l = DEREF_OR_LIST_HDR(peek(), &h);          /* it may be too long to view (HEAP.md "Long lists") */
    need(l, T_LIST);
    n = AUX16(l);
    if (n > ONE_RESERVE(32)) {
        b = rsp;
        l = pop();
        rpush(pop());                           /* b: f */
        rpush(l);                               /* b + 1: the list */
        list_batched(b, n, 1);
        return;
    }
    if (nursery_reserve_n(n, 32, 4)) l = view_top_as(T_LIST);
    --vsp;
    f = pop();
    r = list_alloc(n);
    for (i = 0; i < n; ++i) ELEMS(r)[i] = make_apply(f, ELEMS(l)[i]);
    push(r);
}

static void prim_genlist(void)                  /* f n -> [ (f 0) ... (f (n-1)) ] */
{
    uint16_t n = pop_index(), i, b;
    obj_t *f, *r;
    if (n > ONE_RESERVE(44)) {
        b = rsp;
        rpush(pop());                           /* b: f */
        list_batched(b, n, 0);
        return;
    }
    nursery_reserve_n(n, 44, 4);                /* f is still on the stack: a root */
    f = pop();
    r = list_alloc(n);
    for (i = 0; i < n; ++i) ELEMS(r)[i] = make_apply(f, new_int(i));
    push(r);
}

static void prim_filter(void)                   /* f list. Roots: list, f; kept elements on the stack, or a buffer */
{
    uint16_t b = rsp, n, i, kept = 0;
    obj_t *lo = force_pop_list(&n), *v, *vo;
    uint8_t staged;
    rpush(lo);
    rpush(pop());                               /* f */
    if (!(staged = STAGE_FITS(n, 0))) buffer_push(n);   /* b + 2 */
    for (i = 0; i < n; ++i) {
        call_with(rstack[b + 1], RELEM(b, i, n));
        v = force_pop_as(T_BOOL, &vo);
        if (BOOLVAL(v)) {
            if (staged) push(RELEM(b, i, n)); else list_put(b + 2, kept, RELEM(b, i, n));
            ++kept;
        }
    }
    if (staged) { rsp = b; push(list_from_stack(kept)); return; }
    v = buffer_exact(b + 2, n, kept);
    rsp = b;
    push(v);
}

static void prim_foldl(void)                    /* f z list: the accumulator lives on the value stack */
{
    uint16_t b = rsp, n, i;
    obj_t *lo = force_pop_list(&n), *z;
    rpush(lo);
    z = pop();
    rpush(pop());                               /* f */
    push(z);
    for (i = 0; i < n; ++i) {
        obj_t *acc = pop();
        call_with(rstack[b + 1], acc);          /* g = f acc */
        push(RELEM(b, i, n));
        do_call();                              /* acc' = g x */
        force_top();                            /* strict accumulator */
    }
    rsp = b;
}

/* concatLists' body: pushes the concatenation of the list of lists in
 * rstack[b] -- force each, sum, copy */
static void concat_lists_at(uint16_t b)
{
    uint16_t n, i, total = 0, w = 0, k;
    obj_t h, *e, *r;
    obj_hdr(rstack[b], &h);
    need(&h, T_LIST);
    n = AUX16(&h);
    for (i = 0; i < n; ++i) {
        push(RELEM(b, i, n));
        (void)force_pop_list(&k);
        if ((uint16_t)(total + k) < total) nomem();
        total += k;
        windows_maybe();                        /* no view held: each sublist's would fill the ring */
    }
    nursery_reserve_n(total, 4, 4);             /* all rooted on RSTACK; the copy re-fetches */
    r = list_alloc(total);
    for (i = 0; i < n; ++i) {
        e = follow_list(RELEM(b, i, n), &k);
        list_copy(r, w, e, 0, k);               /* a sublist may be too long to view */
        w += k;
        windows_maybe();
    }
    push(r);
}

static void prim_concatlists(void)              /* [ [..] [..] ] */
{
    uint16_t b = rsp;
    force_top();
    rpush(pop());
    concat_lists_at(b);
    rsp = b;
}

static void prim_concatmap(void)                /* concatLists (map f list), the map strict */
{
    uint16_t b = rsp, n, i;
    obj_t *lo = force_pop_list(&n);
    uint8_t staged;
    rpush(lo);
    rpush(pop());                               /* f */
    if (!(staged = STAGE_FITS(n, 0))) buffer_push(n);   /* b + 2: the mapped lists */
    for (i = 0; i < n; ++i) {
        call_with(rstack[b + 1], RELEM(b, i, n));
        force_top();                            /* staged, the result stays on the stack */
        if (!staged) list_put(b + 2, i, pop());
    }
    if (!staged) { concat_lists_at(b + 2); rsp = b; return; }
    rsp = b;
    push(list_from_stack(n));
    prim_concatlists();
}

static void prim_elem(void)                     /* x list */
{
    uint16_t b = rsp, n, i;
    obj_t *lo = force_pop_list(&n);
    int found = 0;
    rpush(lo);
    rpush(pop());                               /* x */
    for (i = 0; i < n; ++i)
        if (values_equal(RELEM(b, i, n), rstack[b + 1])) { found = 1; break; }
    rsp = b;
    push_bool(found);
}

static void any_all(int want)                   /* f list; `want` decides early */
{
    uint16_t b = rsp, n, i;
    obj_t *lo = force_pop_list(&n), *v, *vo;
    int r = !want;
    rpush(lo);
    rpush(pop());                               /* f */
    for (i = 0; i < n; ++i) {
        call_with(rstack[b + 1], RELEM(b, i, n));
        v = force_pop_as(T_BOOL, &vo);
        if ((BOOLVAL(v) != 0) == want) { r = want; break; }
    }
    rsp = b;
    push_bool(r);
}

/* --- attribute sets ---------------------------------------------------------------------- */
static void prim_attrnames(void)
{
    obj_t *s = view_top_as(T_ATTRS), *r;
    uint16_t n = AUX16(s);
    if (nursery_reserve_n(n, 4, 4)) s = view_top_as(T_ATTRS);
    --vsp;
    r = list_alloc(n);
    memcpy(ELEMS(r), ANAMES(s, n), 4 * n);
    push(r);
}

static void prim_attrvalues(void)
{
    obj_t *s = view_top_as(T_ATTRS), *r;
    uint16_t n = AUX16(s);
    if (nursery_reserve_n(n, 4, 4)) s = view_top_as(T_ATTRS);
    --vsp;
    r = list_alloc(n);
    memcpy(ELEMS(r), AVALUES(s, n), 4 * n);
    push(r);
}

/* hasAttr name set / getAttr name set. Nix forces the NAME first, so a throwing
 * name is caught before a non-set second argument is a type error. Both
 * originals. */
static void force_name_then_set(obj_t **name, obj_t **set)
{
    obj_t *v;
    force_slot(2);
    *set = force_pop_view(&v);
    need(v, T_ATTRS);
    *name = pop();
    v = deref(*name);
    need(v, T_STRING);
    if (CTX(v)) type_err();                     /* forceStringNoCtx: a name has no context */
}

static void prim_hasattr(void)
{
    obj_t *name, *set;
    force_name_then_set(&name, &set);
    push_bool(has_attr(set, name));
}

static void prim_getattr(void)
{
    obj_t *name, *set, *v;
    uint16_t ix;
    force_name_then_set(&name, &set);
    if (!find_attr(set, name, &ix, &v)) err_exit(E_NOATTR);
    push(v);
}

static void prim_intersectattrs(void)           /* names of a that are in b, with b's values */
{
    obj_t *a, *b, *ao, *bo, *r, *v;
    uint16_t na, nb, i, j, k = 0, rb = rsp;
    force_two_orig(&a, &b, &ao, &bo);
    need(a, T_ATTRS); need(b, T_ATTRS);
    na = AUX16(a); nb = AUX16(b);
    for (i = 0; i < na; ++i) {
        a = deref(ao);
        if (has_attr(bo, ANAMES(a, na)[i])) ++k;
    }
    rpush(ao); rpush(bo);                       /* rooted across the reserve */
    nursery_reserve_n(k, ATTR_RESERVE, 4);
    ao = rstack[rb]; bo = rstack[rb + 1];
    rsp = rb;
    r = attrs_alloc(k);
    for (i = 0, k = 0; i < na; ++i) {
        a = deref(ao);
        if (find_attr(bo, ANAMES(a, na)[i], &j, &v)) { b = deref(bo); copy_entry(r, AUX16(r), k, b, nb, j); ++k; }
    }
    push(r);
}

/* Is the STRING `name` (a view) among the (forced) elements of LIST l (original)? */
static int name_in_list(obj_t *name, obj_t *lo)
{
    uint16_t n = AUX16(deref(lo)), j;
    /* list_elem, not deref(lo) each time round: a long mature list evicted by
     * the element derefs is re-copied whole per element (data.c list_elem). */
    for (j = 0; j < n; ++j)
        if (str_eq(name, deref_follow(list_elem(lo, j, n)))) return 1;
    return 0;
}

static void prim_removeattrs(void)              /* set [ names ]: keep entries not in the list */
{
    uint16_t b = rsp, ns, nl, i, k = 0;
    obj_t *s, *l, *so, *lo, *r, *e, *eo;
    force_two_orig(&s, &l, &so, &lo);
    need(s, T_ATTRS); need(l, T_LIST);
    nl = AUX16(l);
    rpush(so);
    rpush(lo);
    for (i = 0; i < nl; ++i) {                  /* force every name */
        push(RELEM(b + 1, i, nl));
        e = force_pop_as(T_STRING, &eo);
        if (CTX(e)) type_err();                 /* forceStringNoCtx */
    }
    so = rstack[b];
    lo = rstack[b + 1];
    s = deref(so);
    ns = AUX16(s);
    for (i = 0; i < ns; ++i) {
        s = deref(so);
        if (!name_in_list(deref(ANAMES(s, ns)[i]), lo)) ++k;
    }
    nursery_reserve_n(k, ATTR_RESERVE, 4);      /* so and lo are still on RSTACK */
    so = rstack[b];
    lo = rstack[b + 1];
    rsp = b;
    r = attrs_alloc(k);
    for (i = 0, k = 0; i < ns; ++i) {
        s = deref(so);
        if (!name_in_list(deref(ANAMES(s, ns)[i]), lo)) { s = deref(so); copy_entry(r, AUX16(r), k, s, ns, i); ++k; }
    }
    push(r);
}

/* Sorted insertion into the fresh ATTRS `set` of capacity `cap` holding *cnt
 * entries, at position pos; a duplicate name is dropped. Nothing here runs
 * bytecode. */
void insert_entry_pos(obj_t *set, uint16_t cap, uint16_t *cnt, obj_t *name, obj_t *value, uint16_t pos)
{
    uint16_t j, k, c, hi, mid;
    obj_t *nv = deref(name), *e;
    /* A binary search: the names so far are sorted and unique, so an equal one
     * met on the way is the duplicate. It was a scan from the start, a
     * str_cmp a name -- 29% of listToAttrs over 200 names (VM.md "Speed"). */
    for (j = 0, hi = *cnt; j < hi; ) {
        mid = (uint16_t)((j + hi) >> 1);
        e = ANAMES(set, cap)[mid];
        c = str_cmp(DEREF(e), nv);
        if (c == 1) return;                     /* first occurrence wins */
        if (c == 2) hi = mid;                   /* existing > new: it goes before */
        else j = mid + 1;
    }
    for (k = *cnt; k > j; --k) {
        HASHES(set)[k] = HASHES(set)[k - 1];
        ANAMES(set, cap)[k] = ANAMES(set, cap)[k - 1];
        AVALUES(set, cap)[k] = AVALUES(set, cap)[k - 1];
        APOS(set, cap)[k] = APOS(set, cap)[k - 1];
    }
    HASHES(set)[j] = hash_str(nv);
    ANAMES(set, cap)[j] = name;
    AVALUES(set, cap)[j] = value;
    APOS(set, cap)[j] = pos;
    ++*cnt;
}

void insert_entry(obj_t *set, uint16_t cap, uint16_t *cnt, obj_t *name, obj_t *value)
{
    insert_entry_pos(set, cap, cnt, name, value, 0);
}

/* ATTRS n p: a literal set, its n (name, value) pairs sorted on the stack;
 * attribute i's position is p + i (none if p is 0). The operands are read
 * here, not in run(): each fetch there is bank-0 code. */
void attrs_literal(void)
{
    uint16_t n = pc[0] | ((uint16_t)pc[1] << 8), p = pc[2] | ((uint16_t)pc[3] << 8), at, i;
    obj_t *o;
    pc += 4;
    nursery_reserve_n(n, ATTR_RESERVE, 4);      /* the pairs are on the stack: roots */
    o = attrs_alloc(n);
    at = vsp - 2 * n;
    for (i = 0; i < n; ++i) {
        attrs_put(o, n, i, vstack[at + 2 * i], vstack[at + 2 * i + 1]);
        if (p) APOS(o, n)[i] = p + i;
    }
    vsp = at;
    push(o);
}

/* --- computed attribute names (BYTECODE.md "Dynamic attribute names") ------------------ */
/* ATTR_NAME: a computed key in a selection, forced. SELECT, TRY_SELECT and
 * HAS_ATTR take nothing but a STRING; this adds the rest of Nix's
 * forceStringNoCtx, no context. The key stays on the stack for them. */
void attr_name(void)
{
    obj_t *v;
    force_top();
    v = deref(peek());
    if (v->tag == T_STRING && CTX(v)) type_err();
}

/* ATTRS_DYN n m: n (name, value) pairs with static names, sorted, then m whose
 * names the generator computed and forced (a THUNK here is its bug: E_TYPE). A null name drops its pair; any
 * other must be a STRING without context; a name already in the set -- static
 * or computed -- is E_DUPATTR, Nix's "dynamic attribute already defined".
 * Everything is on the stack, a root, while the set is reserved. The operands
 * are read here, not in run(): each fetch there is bank-0 code. */
void attrs_dynamic(void)
{
    uint16_t n = pc[0] | ((uint16_t)pc[1] << 8), m = pc[2] | ((uint16_t)pc[3] << 8);
    uint16_t p = pc[4] | ((uint16_t)pc[5] << 8), q = pc[6] | ((uint16_t)pc[7] << 8);
    uint16_t at = vsp - 2 * (n + m), keep = n, cnt = 0, before, i, pos;
    obj_t *nm, *set;
    pc += 8;
    for (i = n; i < n + m; ++i) {
        nm = deref(vstack[at + 2 * i]);
        if (nm->tag == T_NULL) continue;
        if (nm->tag != T_STRING || CTX(nm)) type_err();
        ++keep;
    }
    nursery_reserve_n(keep, ATTR_RESERVE, 4);   /* as ATTRS */
    set = attrs_alloc(keep);
    for (i = 0; i < n + m; ++i) {
        nm = vstack[at + 2 * i];
        if (i >= n && deref(nm)->tag == T_NULL) continue;
        before = cnt;
        if (i < n) pos = p ? p + i : 0;          /* the static names', then the computed */
        else pos = q ? q + (i - n) : 0;
        insert_entry_pos(set, keep, &cnt, nm, vstack[at + 2 * i + 1], pos);
        if (cnt == before) err_exit(E_DUPATTR);
    }
    vsp = at;
    push(set);
}

static void prim_listtoattrs(void)              /* [ { name; value; } ... ] */
{
    uint16_t b = rsp, n, i, cnt = 0, ix, at;
    obj_t *lo, *l = force_pop_as(T_LIST, &lo), *eo, *nm, *no, *set, *av;
    n = AUX16(l);
    rpush(lo);
    /* pass 1, running bytecode: (name, value) pairs onto the value stack */
    for (i = 0; i < n; ++i) {
        push(RELEM(b, i, n));
        (void)force_pop_as(T_ATTRS, &eo);       /* forced and checked */
        rpush(eo);                              /* b+1: the element */
        if (!find_attr(eo, str_name, &ix, &av)) err_exit(E_NOATTR);
        push(av);
        nm = force_pop_as(T_STRING, &no);
        if (CTX(nm)) type_err();                /* forceStringNoCtx */
        push(no);                               /* the name */
        if (!find_attr(rstack[b + 1], str_value, &ix, &av)) err_exit(E_NOATTR);
        push(av);                               /* the value, unforced */
        rsp = b + 1;
    }
    /* the position of each element's `value` (Nix: j->pos), into the scratch
     * bank: the elements are forced, so no bytecode runs from here */
    for (i = 0; i < n; ++i) {
        push(RELEM(b, i, n));
        (void)force_pop_as(T_ATTRS, &eo);
        (void)find_attr(eo, str_value, &ix, &av);
        set = deref(eo);
        SCRATCH_W(i) = APOS(set, AUX16(set))[ix];
    }
    rsp = b;
    /* pass 2: sorted insertion into a fresh set */
    at = vsp - 2 * n;
    nursery_reserve_n(n, 2 * ATTR_RESERVE, 8);  /* the set and its compacted copy; pairs are on the stack */
    set = attrs_alloc(n);                       /* capacity n; column offsets use n */
    for (i = 0; i < n; ++i) {
        windows_maybe();                        /* each insertion views promoted names, and the
                                                   set is young: no view lives past one. Without
                                                   it, after the pass above, 180 promoted names
                                                   filled the ring (eval-okay-big-operations) */
        insert_entry_pos(set, n, &cnt, vstack[at + 2 * i], vstack[at + 2 * i + 1], SCRATCH_W(i));
    }
    vsp = at;
    if (cnt != n) {                             /* duplicates were dropped: compact */
        obj_t *r = attrs_alloc(cnt);
        for (i = 0; i < cnt; ++i) copy_entry(r, cnt, i, set, n, i);
        set = r;
    }
    push(set);
}

/* --- more attribute-set primops: Nix 2.34's, rule by rule ------------------------------ */
/* Nix's forceFunction, on a forced view and its original: a lambda (every
 * primop is one here) or a set with __functor. */
static void need_function(obj_t *v, obj_t *orig)
{
    if (v->tag == T_LAMBDA) return;
    if (v->tag == T_ATTRS && has_attr(orig, str_functor)) return;
    type_err();
}

/* Force the argument k from the top (1 = the top) in place, and check it is a
 * function. */
static void force_function_slot(uint16_t k)
{
    force_slot(k);
    need_function(deref(vstack[vsp - k]), vstack[vsp - k]);
}

/* The value of the attribute a C literal names, or 0: the literal stays with
 * the code, where a static name would be bank 0's. set is an original. */
obj_t *lit_attr(obj_t *set, const char *lit, uint16_t n)
{
    obj_t *s = deref(set);
    uint16_t k = AUX16(s), i;
    for (i = 0; i < k; ++i)
        if (is_lit(deref(ANAMES(s, k)[i]), lit, n)) return AVALUES(deref(set), k)[i];
    return 0;
}

/* LAMBDA_ARGS c a: LAMBDA c, which keeps a + 1 in its aux -- the chunk that
 * builds its builtins.functionArgs set. Operands read here, not in run(). */
void lambda_args(void)
{
    uint16_t c = pc[0] | ((uint16_t)pc[1] << 8), a = pc[2] | ((uint16_t)pc[3] << 8);
    obj_t *o;
    pc += 4;
    if (c >= CHUNK_MAX || a >= CHUNK_MAX) badnbc();
    o = alloc(12);
    SET_HDR(o, T_LAMBDA, a + 1);
    CL_CODE(o) = chunk_info[c].code;
    CL_CTAB(o) = chunk_info[c].ctab;
    CL_ENV(o) = env;
    push(o);
}

/* functionArgs f: a LAMBDA with formals runs its LAMBDA_ARGS chunk, closed,
 * for a fresh set; any other LAMBDA is { }; anything else E_TYPE (Nix's
 * "'functionArgs' requires a function", a __functor set included). */
static void prim_functionargs(void)
{
    obj_t *v, *o;
    uint16_t a;
    (void)force_pop_view(&v);
    if (v->tag != T_LAMBDA) type_err();
    a = AUX16(v);
    if (a == 0) {
        nursery_reserve(8);
        push(attrs_alloc(0));
        return;
    }
    nursery_reserve(12);
    o = alloc(12);
    SET_HDR(o, T_THUNK, 0);
    CL_CODE(o) = chunk_info[a - 1].code;
    CL_CTAB(o) = chunk_info[a - 1].ctab;
    CL_ENV(o) = 0;
    push(o);
    force_top();
}

/* a // b: both sorted by name; a merge, b winning ties. Two passes, since the
 * column offsets depend on the count. Nothing here runs bytecode. */
static obj_t *update(obj_t *a, obj_t *b)
{
    uint16_t na = AUX16(a), nb = AUX16(b), ia, ib, k, n, c;
    obj_t **an = ANAMES(a, na), **bn = ANAMES(b, nb);
    obj_t *o;
    for (ia = ib = k = 0; ia < na && ib < nb; ++k) {
        c = str_cmp(deref(an[ia]), deref(bn[ib]));
        if (c == 0) ++ia; else if (c == 2) ++ib; else { ++ia; ++ib; }
    }
    n = k + (na - ia) + (nb - ib);
    o = attrs_alloc(n);
    for (ia = ib = k = 0; k < n; ++k) {
        if (ib == nb) c = 0;
        else if (ia == na) c = 2;
        else c = str_cmp(deref(an[ia]), deref(bn[ib]));
        if (c == 0) {
            HASHES(o)[k] = HASHES(a)[ia];
            ANAMES(o, n)[k] = an[ia];
            AVALUES(o, n)[k] = AVALUES(a, na)[ia];
            APOS(o, n)[k] = APOS(a, na)[ia];    /* an attribute keeps its position */
            ++ia;
        } else {
            HASHES(o)[k] = HASHES(b)[ib];
            ANAMES(o, n)[k] = bn[ib];
            AVALUES(o, n)[k] = AVALUES(b, nb)[ib];
            APOS(o, n)[k] = APOS(b, nb)[ib];
            if (c == 1) ++ia;
            ++ib;
        }
    }
    return o;
}

/* UPDATE: a // b (run.c's, here because bank 0 is full) */
void op_update(void)
{
    obj_t *a, *b;
    view_two(&a, &b);                           /* operands stay rooted for the reserve */
    if (a->tag != T_ATTRS || b->tag != T_ATTRS) type_err();
    if ((uint16_t)(AUX16(a) + AUX16(b)) < AUX16(a)) nomem();
    if (nursery_reserve_n(AUX16(a) + AUX16(b), ATTR_RESERVE, 4)) view_two(&a, &b);
    vsp -= 2;
    push(update(a, b));
}

/* unsafeGetAttrPos name set: Nix's -- the name a string without context,
 * then the set; null for a missing attribute, or one with no position (Nix's
 * noPos); else mkPos's { column; file; line; }, from the image's position
 * table (BYTECODE.md "File layout"): a u16 count of files, each a u16 length
 * and the bytes, then the positions, each a u16 file, line and column. */
static uint16_t img16(uint16_t off)
{
    const uint8_t *img = (const uint8_t *)IMAGE_BASE;
    return img[off] | ((uint16_t)img[off + 1] << 8);
}

static obj_t *pos_str(uint16_t off, uint16_t n)    /* reserved by the caller */
{
    obj_t *o = str_alloc(n);
    memcpy(STRBYTES(o), (const uint8_t *)IMAGE_BASE + off, n);
    return o;
}

static obj_t *lit_name(const char *t, uint16_t n)  /* reserved by the caller */
{
    obj_t *o = str_alloc(n);
    memcpy(STRBYTES(o), t, n);
    return o;
}

static void prim_unsafegetattrpos(void)
{
    obj_t *nm, *s, *v, *o;
    uint16_t ix, pos, tab, files, f, line, col, at, len, i;
    force_slot(2);                              /* the name first, as Nix */
    nm = deref(vstack[vsp - 2]);
    if (nm->tag != T_STRING || CTX(nm)) type_err();
    force_slot(1);
    s = deref(vstack[vsp - 1]);
    if (s->tag != T_ATTRS) type_err();
    pos = 0;
    tab = img16(16);                            /* the table's offset: an image fits a bank */
    if (find_attr(vstack[vsp - 1], vstack[vsp - 2], &ix, &v)) {
        s = deref(vstack[vsp - 1]);
        pos = APOS(s, AUX16(s))[ix];
    }
    vsp -= 2;
    if (!pos || !tab) { push(obj_null); return; }
    files = img16(tab);
    at = tab + 2;
    for (i = 0; i < files; ++i) at += 2 + img16(at);    /* past the files */
    at += 2 + ((pos - 1) << 2) + ((pos - 1) << 1);      /* position pos: 6 bytes each, from 1 */
    f = img16(at);
    line = img16(at + 2);
    col = img16(at + 4);
    at = tab + 2;
    for (i = 0; i < f; ++i) at += 2 + img16(at);        /* its file */
    len = img16(at);
    /* the set, its three names, the file and two INTs */
    nursery_reserve(3 * ATTR_RESERVE + 4 + 16 + 12 + 12 + round4(len) + 8 + 24);
    o = attrs_alloc(3);
    attrs_put(o, 3, 0, lit_name("column", 6), new_int(col));
    attrs_put(o, 3, 1, lit_name("file", 4), pos_str(at + 2, len));
    attrs_put(o, 3, 2, lit_name("line", 4), new_int(line));
    push(o);
}

static void prim_mapattrs(void)                 /* f set -> { n = f n v; }, each a thunk */
{
    obj_t *s = view_top_as(T_ATTRS), *f, *r;
    uint16_t n = AUX16(s), i;
    if (nursery_reserve_n(n, 72, 4)) s = view_top_as(T_ATTRS);   /* two applications and an entry each */
    f = vstack[vsp - 2];                        /* not forced: Nix does not */
    r = attrs_alloc(n);
    for (i = 0; i < n; ++i) {
        copy_entry(r, n, i, s, n, i);
        APOS(r, n)[i] = 0;                      /* Nix's mapAttrs: no positions */
        AVALUES(r, n)[i] = make_apply(make_apply(f, ANAMES(s, n)[i]), AVALUES(s, n)[i]);
    }
    vsp -= 2;
    push(r);
}

static void prim_catattrs(void)                 /* name [ sets ] -> their values for name, unforced */
{
    uint16_t b = rsp, n, i, found = 0, ix;
    obj_t *lo, *nm, *eo, *av;
    uint8_t staged;
    force_slot(2);                              /* the name first, as Nix */
    nm = deref(vstack[vsp - 2]);
    if (nm->tag != T_STRING || CTX(nm)) type_err();
    lo = force_pop_list(&n);
    rpush(lo);
    rpush(pop());                               /* b+1: the name */
    if (!(staged = STAGE_FITS(n, 0))) buffer_push(n);   /* b + 2 */
    for (i = 0; i < n; ++i) {
        push(RELEM(b, i, n));
        (void)force_pop_as(T_ATTRS, &eo);
        if (find_attr(eo, rstack[b + 1], &ix, &av)) {
            if (staged) push(av); else list_put(b + 2, found, av);
            ++found;
        }
    }
    if (staged) { rsp = b; push(list_from_stack(found)); return; }
    av = buffer_exact(b + 2, n, found);
    rsp = b;
    push(av);
}

/* groupBy f list: f forced first, then the list; each element's group is f's
 * value, a STRING without context. Groups keep their elements in order. */
static void prim_groupby(void)
{
    uint16_t b = rsp, n, i, j, k, at, groups = 0, cnt = 0, size;
    obj_t *lo, *l, *g, *go, *set, *r;
    force_function_slot(2);
    l = force_pop_as(T_LIST, &lo);
    n = AUX16(l);
    rpush(lo);
    rpush(pop());                               /* b+1: f */
    at = vsp;
    for (i = 0; i < n; ++i) {                   /* (group, element) pairs on the stack */
        call_with(rstack[b + 1], RELEM(b, i, n));
        g = force_pop_as(T_STRING, &go);
        if (CTX(g)) type_err();
        push(go);
        push(RELEM(b, i, n));
    }
    rsp = b;
    for (i = 0; i < n; ++i) {                   /* the first of each group */
        for (j = 0; j < i && str_cmp(deref(vstack[at + 2 * j]), deref(vstack[at + 2 * i])) != 1; ++j) ;
        if (j == i) ++groups;
    }
    nursery_reserve_n(n, 24, 8);                /* the set, and a list per group: pairs are on the stack */
    set = attrs_alloc(groups);
    for (i = 0; i < n; ++i) {
        for (j = 0; j < i && str_cmp(deref(vstack[at + 2 * j]), deref(vstack[at + 2 * i])) != 1; ++j) ;
        if (j < i) continue;                    /* not the first of its group */
        for (size = 0, k = i; k < n; ++k)
            if (str_cmp(deref(vstack[at + 2 * k]), deref(vstack[at + 2 * i])) == 1) ++size;
        r = list_alloc(size);
        for (size = 0, k = i; k < n; ++k)
            if (str_cmp(deref(vstack[at + 2 * k]), deref(vstack[at + 2 * i])) == 1)
                ELEMS(r)[size++] = vstack[at + 2 * k + 1];
        insert_entry(set, groups, &cnt, vstack[at + 2 * i], r);
    }
    vsp = at;
    push(set);
}

/* zipAttrsWith f [ sets ]: f forced, the list, each set; every name once,
 * whose value is the thunk f name [ its values, in list order ]. */
static void prim_zipattrswith(void)
{
    uint16_t b = rsp, n, i, j, k, m, at, names = 0, total = 0, cnt = 0, size, ix;
    obj_t *lo, *l, *eo, *e, *set, *r, *av;
    force_function_slot(2);
    l = force_pop_as(T_LIST, &lo);
    n = AUX16(l);
    rpush(lo);
    rpush(pop());                               /* b+1: f */
    at = vsp;
    for (i = 0; i < n; ++i) {                   /* the forced sets on the stack */
        push(RELEM(b, i, n));
        e = force_pop_as(T_ATTRS, &eo);
        total += AUX16(e);
        push(eo);
    }
    for (i = 0; i < n; ++i) {                   /* then each name not seen before */
        e = deref(vstack[at + i]);
        m = AUX16(e);
        for (k = 0; k < m; ++k) {
            for (j = 0; j < names; ++j)
                if (str_cmp(deref(vstack[at + n + j]), deref(ANAMES(deref(vstack[at + i]), m)[k])) == 1) break;
            if (j == names) { push(ANAMES(deref(vstack[at + i]), m)[k]); ++names; }
        }
    }
    nursery_reserve_n(total, 84, 8);            /* an entry, a list and two applications per name */
    set = attrs_alloc(names);
    for (j = 0; j < names; ++j) {
        for (size = 0, i = 0; i < n; ++i) size += find_attr(vstack[at + i], vstack[at + n + j], &ix, &av);
        r = list_alloc(size);
        for (size = 0, i = 0; i < n; ++i)
            if (find_attr(vstack[at + i], vstack[at + n + j], &ix, &av)) ELEMS(r)[size++] = av;
        insert_entry(set, names, &cnt, vstack[at + n + j],
                     make_apply(make_apply(rstack[b + 1], vstack[at + n + j]), r));
    }
    rsp = b;
    vsp = at;
    push(set);
}

/* genericClosure { startSet; operator; }: breadth first from startSet, an
 * element kept when its key equals no kept key's (std::map's equality: neither
 * is less, so a NaN key equals every other). The work list is the stack, in
 * (element, key) pairs: a duplicate's element becomes 0, and the elements left
 * are the result, in order. */
static void prim_genericclosure(void)
{
    uint16_t b = rsp, at, q, j, n, i, kept = 0;
    obj_t *ao, *l, *lo, *v, *eo;
    int c;
    (void)force_pop_as(T_ATTRS, &ao);
    rpush(ao);                                  /* b: the argument */
    if (!(v = lit_attr(ao, "startSet", 8))) err_exit(E_NOATTR);
    push(v);
    l = force_pop_as(T_LIST, &lo);
    if (AUX16(l) == 0) { rsp = b; push(lo); return; }   /* Nix returns it before reading operator */
    rpush(lo);                                  /* b+1: startSet */
    if (!(v = lit_attr(rstack[b], "operator", 8))) err_exit(E_NOATTR);
    push(v);
    force_function_slot(1);
    rpush(pop());                               /* b+2: operator */
    at = vsp;
    n = AUX16(deref(rstack[b + 1]));
    for (i = 0; i < n; ++i) { push(RELEM(b + 1, i, n)); push(0); }
    for (q = at; q < vsp; q += 2) {
        push(vstack[q]);
        (void)force_pop_as(T_ATTRS, &eo);
        vstack[q] = eo;
        if (!(v = lit_attr(eo, "key", 3))) err_exit(E_NOATTR);
        push(v);
        force_top();
        vstack[q + 1] = pop();
        for (j = at; j < q; j += 2) {
            if (!vstack[j]) continue;
            push(vstack[j + 1]);
            push(vstack[q + 1]);
            c = cmp_values();
            if (c == 1 || c == 3) break;        /* the same key */
        }
        if (j < q) { vstack[q] = 0; continue; }
        ++kept;
        call_with(rstack[b + 2], vstack[q]);
        l = force_pop_as(T_LIST, &lo);
        n = AUX16(l);
        rpush(lo);                              /* b+3 */
        for (i = 0; i < n; ++i) { push(RELEM(b + 3, i, n)); push(0); }
        rsp = b + 3;
    }
    rsp = b;
    nursery_reserve_n(kept, 4, 4);
    l = list_alloc(kept);
    for (i = 0, q = at; q < vsp; q += 2) if (vstack[q]) ELEMS(l)[i++] = vstack[q];
    vsp = at;
    push(l);
}

/* --- sort: Nix 2.34's peeksort ---------------------------------------------------------- */
/* Ported from Nix's libutil/include/nix/util/sort.hh (LGPL-2.1, as Nix),
 * step for step, so that a comparator that is no strict weak order gives
 * Nix's answer too: sort (a: b: true) [ 1 2 3 ] is [ 3 2 1 ]. Nix adapted it
 * from the reference implementation at https://github.com/sebawild/powersort,
 * under this notice:
 *
 *   MIT License
 *
 *   Copyright (c) 2022 Sebastian Wild
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a
 *   copy of this software and associated documentation files (the
 *   "Software"), to deal in the Software without restriction, including
 *   without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to permit
 *   persons to whom the Software is furnished to do so, subject to the
 *   following conditions:
 *
 *   The above copyright notice and this permission notice shall be included
 *   in all copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 *   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 *   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN
 *   NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 *   DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 *   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
 *   USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * The range is value-stack slots, and the working buffer the n slots after
 * them, where 2n + 8 fit the stack: the comparator runs bytecode, which may
 * collect, and the stack is a root that never moves. Past that (sort_long,
 * HEAP.md "Long lists") a slot is SORT_DATA + i, element i of the data list
 * in rstack[fk + 1], or SORT_BUF + i, element i of the buffer in
 * rstack[fk + 2], both n long (n < 16K: i fits below bit 14), each list
 * re-read from the root stack at every access. fk is the comparator's rstack
 * slot -- a parameter, not a static, as a comparator may itself sort. */
#define SORT_DATA 0x8000U
#define SORT_BUF  0xC000U
#define SORT_GET(fk, x)  (((x) & SORT_DATA) ? sort_lget(fk, x) : vstack[x])

static obj_t *sort_lget(uint16_t fk, uint16_t x)   /* one element off the card when mature, no view */
{
    return list_elem(rstack[fk + 1 + ((x & 0x4000U) != 0)], x & 0x3FFFU, LIST_READ_MIN);
}

/* Through the barrier: either list may have been promoted, and what goes in
 * may be younger (an element forced after). */
static void sort_lset(uint16_t fk, uint16_t x, obj_t *v)
{
    list_put(fk + 1 + ((x & 0x4000U) != 0), x & 0x3FFFU, v);
}

static int sort_less(uint16_t fk, uint16_t x, uint16_t y)   /* comp(*x, *y) */
{
    obj_t *v, *vo;
    call_with(rstack[fk], SORT_GET(fk, x));
    push(SORT_GET(fk, y));
    do_call();
    v = force_pop_as(T_BOOL, &vo);
    return BOOLVAL(v);
}

static void sort_swap(uint16_t fk, uint16_t x, uint16_t y)
{
    obj_t *t;
    if (x & SORT_DATA) {                        /* x's element on the stack: a store may collect */
        push(sort_lget(fk, x));
        sort_lset(fk, x, sort_lget(fk, y));
        sort_lset(fk, y, pop());
        return;
    }
    t = vstack[x];
    vstack[x] = vstack[y];
    vstack[y] = t;
}

/* sort_merge in the lists: the same comparisons in the same order */
static void sort_merge_long(uint16_t fk, uint16_t begin, uint16_t middle, uint16_t end)
{
    uint16_t wl = SORT_BUF, wm = SORT_BUF + (middle - begin), wr = wm, we = SORT_BUF + (end - begin), out = begin;
    for (; wl != we; ++wl, ++out) sort_lset(fk, wl, sort_lget(fk, out));
    wl = SORT_BUF;
    out = begin;
    while (wl != wm && wr != we) {
        if (!sort_less(fk, wr, wl)) sort_lset(fk, out, sort_lget(fk, wl++));
        else                        sort_lset(fk, out, sort_lget(fk, wr++));
        ++out;
    }
    for (; wl != wm; ++wl, ++out) sort_lset(fk, out, sort_lget(fk, wl));
    for (; wr != we; ++wr, ++out) sort_lset(fk, out, sort_lget(fk, wr));
}

/* [begin, middle) and [middle, end) are sorted: merge them through the
 * buffer at wb. Taking from the left unless right < left keeps it stable. */
static void sort_merge(uint16_t fk, uint16_t begin, uint16_t middle, uint16_t end, uint16_t wb)
{
    uint16_t wl = wb, wm = wb + (middle - begin), wr = wm, we = wb + (end - begin), out = begin;
    if (begin & SORT_DATA) { sort_merge_long(fk, begin, middle, end); return; }
    memcpy(&vstack[wb], &vstack[begin], 4 * (end - begin));
    while (wl != wm && wr != we)
        vstack[out++] = !sort_less(fk, wr, wl) ? vstack[wl++] : vstack[wr++];
    while (wl != wm) vstack[out++] = vstack[wl++];
    while (wr != we) vstack[out++] = vstack[wr++];
}

static void sort_insertion(uint16_t fk, uint16_t begin, uint16_t end)
{
    uint16_t cur, ip;
    if (begin == end) return;
    for (cur = begin + 1; cur != end; ++cur)
        for (ip = cur; ip != begin && sort_less(fk, ip, ip - 1); --ip)
            sort_swap(fk, ip, ip - 1);
}

/* The maximal i <= end with [begin, i) strictly decreasing (weak = 0), or
 * weakly increasing (weak = 1: the comparator negated, as Nix's not_fn). */
static uint16_t sort_prefix(uint16_t fk, uint16_t begin, uint16_t end, int weak)
{
    if (begin == end) return begin;
    while (begin + 1 != end && sort_less(fk, begin + 1, begin) != weak) ++begin;
    return begin + 1;
}

/* The minimal i >= begin with [i, end) strictly decreasing, or weakly
 * increasing. */
static uint16_t sort_suffix(uint16_t fk, uint16_t begin, uint16_t end, int weak)
{
    if (begin == end) return end;
    while (end - 1 > begin && sort_less(fk, end - 1, end - 2) != weak) --end;
    return end - 1;
}

/* Sorts [begin, end), [begin, lre) and [rrb, end) being sorted already. */
static void sort_peek(uint16_t fk, uint16_t wb, uint16_t begin, uint16_t end, uint16_t lre, uint16_t rrb)
{
    uint16_t middle, i, j, x, y;
    stack_check();
    if (lre == end || rrb == begin) return;
    if (end - begin <= 16) { sort_insertion(fk, begin, end); return; }
    middle = begin + (end - begin) / 2;
    if (middle <= lre) {
        sort_peek(fk, wb, lre, end, lre + 1, rrb);
        sort_merge(fk, begin, lre, end, wb);
        return;
    }
    if (middle >= rrb) {
        sort_peek(fk, wb, begin, rrb, lre, rrb - 1);
        sort_merge(fk, begin, rrb, end, wb);
        return;
    }
    if (!sort_less(fk, middle, middle - 1)) {   /* *(middle - 1) <= *middle */
        i = sort_suffix(fk, lre, middle, 1);
        j = sort_prefix(fk, middle - 1, rrb, 1);
    } else {
        i = sort_suffix(fk, lre, middle, 0);
        j = sort_prefix(fk, middle - 1, rrb, 0);
        for (x = i, y = j; x + 1 < y; ++x, --y) sort_swap(fk, x, y - 1);   /* std::reverse(i, j) */
    }
    if (i == begin && j == end) return;         /* a single run */
    if (middle - i < j - middle) {
        sort_peek(fk, wb, begin, i, lre, i - 1);
        sort_peek(fk, wb, i, end, j, rrb);
        sort_merge(fk, begin, i, end, wb);
    } else {
        sort_peek(fk, wb, begin, j, lre, i);
        sort_peek(fk, wb, j, end, j + 1, rrb);
        sort_merge(fk, begin, j, end, wb);
    }
}

/* sort past the value stack: rstack[b] the list, b + 1 f. The data list
 * (b + 2) takes the elements as they are forced; the buffer (b + 3) is
 * allocated after, so its reserve may promote the data. The answer is the
 * data list, n long. */
static void sort_long(uint16_t b, uint16_t n)
{
    uint16_t i;
    obj_t *r;
    buffer_push(n);                             /* b + 2: the data */
    for (i = 0; i < n; ++i) {
        push(RELEM(b, i, n));
        force_top();
        list_put(b + 2, i, pop());
        windows_maybe();                        /* no view held: each forced element's would fill the ring */
    }
    buffer_push(n);                             /* b + 3: the working buffer */
    sort_peek(b + 1, SORT_BUF, SORT_DATA, SORT_DATA + n, SORT_DATA, SORT_DATA + n);
    r = rstack[b + 2];
    rsp = b;
    push(r);
}

/* sort f list: the list forced; if it is empty, that is the answer and f is
 * never forced. Otherwise f (a function), then each element, in order, as
 * Nix does, and peeksort: on the value stack where 2n + 8 slots fit, else in
 * two lists (sort_long). */
static void prim_sort(void)
{
    uint16_t b = rsp, n, i, at;
    obj_t *lo = force_pop_list(&n);
    if (n == 0) { --vsp; push(lo); return; }
    rpush(lo);
    force_function_slot(1);
    rpush(pop());                               /* b+1: f */
    if ((uint16_t)(VSTACK_N - vsp) < 2 * n + 8) { sort_long(b, n); return; }
    at = vsp;
    for (i = 0; i < n; ++i) { push(RELEM(b, i, n)); force_top(); }
    for (i = 0; i < n; ++i) push(0);            /* the working buffer: n slots */
    /* Nix's special cases for 1 and 2 elements make the comparisons insertion
     * sort makes, which is where sort_peek sends them. */
    sort_peek(b + 1, at + n, at, at + n, at, at + n);
    vsp = at + n;
    rsp = b;
    push(list_from_stack(n));
}

/* partition past what the stack can stage (STAGE_FITS): rstack[b] the list,
 * b + 1 f; a buffer each for right and wrong at the list's length. */
static void partition_buffered(uint16_t b, uint16_t n)
{
    uint16_t i, nr = 0, nw = 0;
    obj_t *v, *vo, *r, *w;
    buffer_push(n);                             /* b + 2: right */
    buffer_push(n);                             /* b + 3: wrong; its reserve may promote right */
    for (i = 0; i < n; ++i) {
        call_with(rstack[b + 1], RELEM(b, i, n));
        v = force_pop_as(T_BOOL, &vo);
        if (BOOLVAL(v)) list_put(b + 2, nr++, RELEM(b, i, n));
        else            list_put(b + 3, nw++, RELEM(b, i, n));
    }
    nursery_reserve_n(n, 4, 8 + 32);            /* both lists and the 2-entry set */
    r = list_alloc(nr);
    list_copy(r, 0, rstack[b + 2], 0, nr);
    w = list_alloc(nw);
    list_copy(w, 0, rstack[b + 3], 0, nw);
    rsp = b;
    v = attrs_alloc(2);
    attrs_put(v, 2, 0, str_right, r);
    attrs_put(v, 2, 1, str_wrong, w);
    push(v);
}

static void prim_partition(void)                /* f list -> { right; wrong; } */
{
    uint16_t b = rsp, n, i, nr = 0, nw = 0, at;
    obj_t *lo = force_pop_list(&n), *v, *vo, *r, *w;
    rpush(lo);
    rpush(pop());                               /* f */
    if (!STAGE_FITS(n, 1)) { partition_buffered(b, n); return; }
    for (i = 0; i < n; ++i) {                   /* (element, verdict) pairs on the stack */
        call_with(rstack[b + 1], RELEM(b, i, n));
        v = force_pop_as(T_BOOL, &vo);
        push(RELEM(b, i, n));
        push(BOOLVAL(v) ? obj_true : obj_false);
    }
    rsp = b;
    at = vsp - 2 * n;
    for (i = 0; i < n; ++i) if (vstack[at + 2 * i + 1] == obj_true) ++nr; else ++nw;
    nursery_reserve_n(n, 4, 8 + 32);            /* both lists and the 2-entry set; pairs on the stack */
    r = list_alloc(nr);
    w = list_alloc(nw);
    for (i = 0, nr = 0, nw = 0; i < n; ++i) {
        if (vstack[at + 2 * i + 1] == obj_true) ELEMS(r)[nr++] = vstack[at + 2 * i];
        else                                     ELEMS(w)[nw++] = vstack[at + 2 * i];
    }
    vsp = at;
    v = attrs_alloc(2);
    attrs_put(v, 2, 0, str_right, r);
    attrs_put(v, 2, 1, str_wrong, w);
    push(v);
}

/* --- errors, forcing, types --------------------------------------------------------------- */
_Noreturn static void throw_exit(uint8_t code)
{
    obj_t *so, *s = force_pop_as(T_STRING, &so);
    *(obj_t **)RESULT_ADDR = so;                /* the message travels in RESULT */
    (void)s;
    err_exit(code);
}

static void prim_seq(void)                      /* a b: force a, return b */
{
    rpush(pop());
    force_top();
    pop();
    push(rpop());
}

static void prim_deepseq(void)
{
    rpush(pop());
    deep_force_top();
    pop();
    push(rpop());
}

static void prim_typeof(void)
{
    switch (force_pop_tag()) {
    case T_INT:    push(str_int); break;
    case T_FLOAT:  push(str_float); break;
    case T_BOOL:   push(str_bool); break;
    case T_NULL:   push(str_null); break;
    case T_STRING: push(str_string); break;
    case T_LIST:   push(str_list); break;
    case T_ATTRS:  push(str_set); break;
    case T_LAMBDA: push(str_lambda); break;
    case T_PATH:   push(str_path); break;
    default:       type_err();
    }
}

static void is_tag(uint8_t tag)
{
    push_bool(force_pop_tag() == tag);
}

/* tryEval: save a frame, force the argument; a throw or a failed assert inside
 * unwinds here (err_exit) with everything restored, and the result set says
 * so. { success = ...; value = ...; } */
static void prim_tryeval(void)
{
    struct catch_frame *c;
    obj_t *v, *o;
    int ok;
    if (catch_n >= CATCH_N) nomem();
    c = &catches[catch_n];
    c->vsp = vsp;                               /* the argument is still on the stack */
    c->env = env;
    c->pc = pc;
    c->ctab = ctab;
    c->fstack_n = fstack_n;
    c->rsp = rsp;
    ++catch_n;
    if (setjmp(c->jb) == 0) {
        force_top();
        --catch_n;
        v = pop();
        ok = 1;
    } else {
        pop();                                  /* the argument's slot */
        v = obj_false;
        ok = 0;
    }
    rpush(v);
    o = attrs_alloc(2);
    attrs_put(o, 2, 0, str_success, ok ? obj_true : obj_false);
    attrs_put(o, 2, 1, str_value, rpop());
    push(o);
}

/* --- arithmetic --------------------------------------------------------------------------- */
/* Nix 2.34 checks + - * / for overflow and makes it an error, never a wrap
 * (primops.cc, eval.cc: "integer overflow in adding ..."). run.c does the
 * arithmetic and calls these, which are here because bank 0 is full. For +
 * and - the sign bits decide: a sum overflows when both operands have one
 * sign and the result the other, a difference when the operands' signs differ
 * and the result's is not the first's. */
#define SIGN(x) (BYTE_OF(x, 7) & 0x80)
int64_t add_checked(int64_t x, int64_t y)
{
    int64_t r = (int64_t)((uint64_t)x + (uint64_t)y);
    if (SIGN(x) == SIGN(y) && SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);
    return r;
}

int64_t sub_checked(int64_t x, int64_t y)
{
    int64_t r = (int64_t)((uint64_t)x - (uint64_t)y);
    if (SIGN(x) != SIGN(y) && SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);
    return r;
}

/* Did a * b or a / b leave the 64-bit range? (Nix 2.34: "integer overflow in
 * multiplying", "... dividing".) a and b are 8-byte little-endian INT
 * payloads; run.c has the low 64 bits of the answer already, from the card's
 * ALU64 or alu_cpu, and calls this after every MUL and DIV. */
static int fits32(const uint8_t *x)             /* -2^31 .. 2^31 - 1 */
{
    return x[3] & 0x80 ? (x[4] & x[5] & x[6] & x[7]) == 0xFF : (x[4] | x[5] | x[6] | x[7]) == 0;
}

static uint64_t magnitude(const uint8_t *x)     /* |x|; the minimum's is 2^63 */
{
    int64_t v;
    memcpy(&v, x, 8);
    return x[7] & 0x80 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
}

void alu_overflow(uint8_t op, const uint8_t *a, const uint8_t *b)
{
    uint64_t ua, ub, lim;
    if (op != A_MUL) {                          /* only the minimum / -1 does not fit */
        if ((b[0] & b[1] & b[2] & b[3] & b[4] & b[5] & b[6] & b[7]) == 0xFF &&
            a[7] == 0x80 && (a[0] | a[1] | a[2] | a[3] | a[4] | a[5] | a[6]) == 0)
            err_exit(E_OVERFLOW);
        return;
    }
    if (fits32(a) && fits32(b)) return;         /* |ab| <= 2^62: nearly every multiply */
    ua = magnitude(a);
    ub = magnitude(b);
    if (ua == 0 || ub == 0) return;
    /* |ab| may reach 2^63 when the product is negative, 2^63 - 1 otherwise. */
    lim = (a[7] ^ b[7]) & 0x80 ? (uint64_t)1 << 63 : ((uint64_t)1 << 63) - 1;
    if (ub > lim / ua) err_exit(E_OVERFLOW);
}

/* --- bit operations ---------------------------------------------------------------------- */
static void bitop(uint8_t which)
{
    obj_t *a, *b;
    int64_t r;
    binary_ints(&a, &b);
    switch (which) {
    case 0:  r = INTVAL(a) & INTVAL(b); break;
    case 1:  r = INTVAL(a) | INTVAL(b); break;
    default: r = INTVAL(a) ^ INTVAL(b); break;
    }
    push(new_int(r));
}

/* --- the table ---------------------------------------------------------------------------- */
void op_prim(void)
{
    uint16_t id = *pc++;
    switch (id) {
    case PRIM_LENGTH:          prim_length(); break;
    case PRIM_HEAD:            prim_head(); break;
    case PRIM_TAIL:            prim_tail(); break;
    case PRIM_ELEMAT:          prim_elemat(); break;
    case PRIM_MAP:             prim_map(); break;
    case PRIM_FILTER:          prim_filter(); break;
    case PRIM_FOLDL:           prim_foldl(); break;
    case PRIM_CONCATLISTS:     prim_concatlists(); break;
    case PRIM_GENLIST:         prim_genlist(); break;
    case PRIM_ELEM:            prim_elem(); break;
    case PRIM_ANY:             any_all(1); break;
    case PRIM_ALL:             any_all(0); break;
    case PRIM_CONCATMAP:       prim_concatmap(); break;
    case PRIM_ATTRNAMES:       prim_attrnames(); break;
    case PRIM_ATTRVALUES:      prim_attrvalues(); break;
    case PRIM_HASATTR:         prim_hasattr(); break;
    case PRIM_GETATTR:         prim_getattr(); break;
    case PRIM_STRINGLENGTH:    prim_stringlength(); break;
    case PRIM_SUBSTRING:       prim_substring(); break;
    case PRIM_TOSTRING:        prim_tostring(); break;
    case PRIM_CONCATSTRINGSSEP: prim_concatstringssep(); break;
    case PRIM_THROW:           throw_exit(E_THROW); break;
    case PRIM_ABORT:           throw_exit(E_ABORT); break;
    case PRIM_SEQ:             prim_seq(); break;
    case PRIM_DEEPSEQ:         prim_deepseq(); break;
    case PRIM_TYPEOF:          prim_typeof(); break;
    case PRIM_ISINT:           is_tag(T_INT); break;
    case PRIM_ISBOOL:          is_tag(T_BOOL); break;
    case PRIM_ISSTRING:        is_tag(T_STRING); break;
    case PRIM_ISNULL:          is_tag(T_NULL); break;
    case PRIM_ISLIST:          is_tag(T_LIST); break;
    case PRIM_ISATTRS:         is_tag(T_ATTRS); break;
    case PRIM_ISFUNCTION:      is_tag(T_LAMBDA); break;
    case PRIM_ADD:             op_arith(OP_ADD); break;
    case PRIM_SUB:             op_arith(OP_SUB); break;
    case PRIM_MUL:             op_arith(OP_MUL); break;
    case PRIM_DIV:             op_arith(OP_DIV); break;
    case PRIM_LESSTHAN:        op_arith(OP_LT); break;
    case PRIM_BITAND:          bitop(0); break;
    case PRIM_BITOR:           bitop(1); break;
    case PRIM_BITXOR:          bitop(2); break;
    case PRIM_LISTTOATTRS:     prim_listtoattrs(); break;
    case PRIM_INTERSECTATTRS:  prim_intersectattrs(); break;
    case PRIM_REMOVEATTRS:     prim_removeattrs(); break;
    case PRIM_PARTITION:       prim_partition(); break;
    case PRIM_BASENAMEOF:      prim_basenameof(); break;
    case PRIM_DIROF:           prim_dirof(); break;
    case PRIM_TRYEVAL:         prim_tryeval(); break;
    case PRIM_HASHSTRING:      prim_hashstring(); break;
    case PRIM_DERIVATIONSTRICT: prim_derivationstrict(); break;
    case PRIM_HASCONTEXT:      prim_hascontext(); break;
    case PRIM_UNSAFEDISCARDSTRINGCONTEXT: prim_unsafediscardstringcontext(); break;
    case PRIM_UNSAFEDISCARDOUTPUTDEPENDENCY: prim_unsafediscardoutputdependency(); break;
    case PRIM_ADDDRVOUTPUTDEPENDENCIES: prim_adddrvoutputdependencies(); break;
    case PRIM_GETCONTEXT:      prim_getcontext(); break;
    case PRIM_APPENDCONTEXT:   prim_appendcontext(); break;
    case PRIM_TOFILE:          prim_tofile(); break;
    case PRIM_ISFLOAT:         is_tag(T_FLOAT); break;
    case PRIM_FLOOR:           prim_floor(); break;
    case PRIM_CEIL:            prim_ceil(); break;
    case PRIM_MAPATTRS:        prim_mapattrs(); break;
    case PRIM_CATATTRS:        prim_catattrs(); break;
    case PRIM_GROUPBY:         prim_groupby(); break;
    case PRIM_ZIPATTRSWITH:    prim_zipattrswith(); break;
    case PRIM_ISPATH:          is_tag(T_PATH); break;
    case PRIM_GENERICCLOSURE:  prim_genericclosure(); break;
    case PRIM_SORT:            prim_sort(); break;
    case PRIM_COMPAREVERSIONS: prim_compareversions(); break;
    case PRIM_SPLITVERSION:    prim_splitversion(); break;
    case PRIM_PARSEDRVNAME:    prim_parsedrvname(); break;
    case PRIM_REPLACESTRINGS:  prim_replacestrings(); break;
    case PRIM_FUNCTIONARGS:    prim_functionargs(); break;
    case PRIM_TOJSON:          prim_tojson(); break;
    case PRIM_FROMJSON:        prim_fromjson(); break;
    case PRIM_TOXML:           prim_toxml(); break;
    case PRIM_TOPATH:          prim_topath(); break;
    case PRIM_MATCH:           prim_match(); break;
    case PRIM_SPLIT:           prim_split(); break;
    case PRIM_PATHEXISTS:      prim_pathexists(); break;     /* gsos.c */
    case PRIM_READFILE:        prim_readfile(); break;
    case PRIM_READFILETYPE:    prim_readfiletype(); break;
    case PRIM_READDIR:         prim_readdir(); break;
    case PRIM_HASHFILE:        prim_hashfile(); break;
    case PRIM_GETENV:          prim_getenv(); break;
    case PRIM_FETCHGIT: case PRIM_FETCHMERCURIAL: case PRIM_FETCHTARBALL: case PRIM_FETCHTREE:
    case PRIM_FETCHURL: case PRIM_GETFLAKE: case PRIM_PATH: case PRIM_STOREPATH:
                               prim_gsos(id, 1);
    case PRIM_FILTERSOURCE:    prim_gsos(id, 2);
    case PRIM_FINDFILE:        prim_findfile(); break;
    case PRIM_IMPORT:          prim_import(0);
    case PRIM_SCOPEDIMPORT:    prim_import(1);
    case PRIM_FROMTOML:        prim_fromtoml(); break;
    case PRIM_PATHINTERP:      prim_pathinterp(); break;
    case PRIM_UNSAFEGETATTRPOS: prim_unsafegetattrpos(); break;
    default:                   err_exit(E_BADOP);
    }
}
