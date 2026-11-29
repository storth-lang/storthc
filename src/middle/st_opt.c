#include "st_opt.h"

#include <stdlib.h>
#include <string.h>

static void *ST_zalloc(ST_arena_t *arena, u64 n) {
    return ST_arena_push_zeroed(arena, n ? n : 1);
}

#define ST_VEC_PUSH(arena, ptr, n, cap, item)                                                      \
    do {                                                                                           \
        if ((n) == (cap)) {                                                                        \
            u32 ST_nc_ = (cap) ? (cap) * 2 : 16;                                                   \
            void *ST_np_ = ST_arena_push((arena), sizeof(*(ptr)) * (u64)ST_nc_);                   \
            if (n)                                                                                 \
                memcpy(ST_np_, (ptr), sizeof(*(ptr)) * (u64)(n));                                  \
            (ptr) = ST_np_;                                                                        \
            (cap) = ST_nc_;                                                                        \
        }                                                                                          \
        (ptr)[(n)++] = (item);                                                                     \
    } while (0)

enum {
    R_VAL,
    R_LOAD_ADDR,
    R_STORE_ADDR,
    R_STORE_VAL,
    R_MEMSET_ADDR,
    R_MEMARG_ADDR,
    R_ADDR_BASE,
    R_ADDR_INDEX,
    R_CAST,
    R_ASM_REF,
    R_CALL_ARG,
    R_CALLEE,
    R_PHI,
};

typedef void (*ST_opr_cb)(ST_ir_inst_t **slot, int role, ST_ir_inst_t *user, void *ud);

static void ST_opr_each(ST_ir_inst_t *in, ST_opr_cb cb, void *ud) {
    switch (in->kind) {
        case ST_IR_ADD:
        case ST_IR_SUB:
        case ST_IR_MUL:
        case ST_IR_SDIV:
        case ST_IR_UDIV:
        case ST_IR_SREM:
        case ST_IR_UREM:
        case ST_IR_FADD:
        case ST_IR_FSUB:
        case ST_IR_FMUL:
        case ST_IR_FDIV:
        case ST_IR_AND:
        case ST_IR_OR:
        case ST_IR_XOR:
        case ST_IR_SHL:
        case ST_IR_LSHR:
        case ST_IR_ASHR:
        case ST_IR_ICMP_EQ:
        case ST_IR_ICMP_NE:
        case ST_IR_ICMP_SLT:
        case ST_IR_ICMP_SLE:
        case ST_IR_ICMP_SGT:
        case ST_IR_ICMP_SGE:
        case ST_IR_ICMP_ULT:
        case ST_IR_ICMP_ULE:
        case ST_IR_ICMP_UGT:
        case ST_IR_ICMP_UGE:
        case ST_IR_FCMP_EQ:
        case ST_IR_FCMP_NE:
        case ST_IR_FCMP_LT:
        case ST_IR_FCMP_LE:
        case ST_IR_FCMP_GT:
        case ST_IR_FCMP_GE:
            cb(&in->bin.l, R_VAL, in, ud);
            cb(&in->bin.r, R_VAL, in, ud);
            break;
        case ST_IR_NEG:
        case ST_IR_FNEG:
        case ST_IR_NOT:
            cb(&in->unary.v, R_VAL, in, ud);
            break;
        case ST_IR_CAST:
            cb(&in->cast.v, R_CAST, in, ud);
            break;
        case ST_IR_CALL:
            ST_forrange(0, in->call.args.count) cb(&in->call.args.items[i], R_CALL_ARG, in, ud);
            break;
        case ST_IR_CALL_INDIRECT:
            cb(&in->call_ind.callee_ptr, R_CALLEE, in, ud);
            ST_forrange(0, in->call_ind.args.count)
                cb(&in->call_ind.args.items[i], R_CALL_ARG, in, ud);
            break;
        case ST_IR_EXTRACT_OP:
            cb(&in->extract.agg, R_VAL, in, ud);
            break;
        case ST_IR_MEM_ARG:
            cb(&in->mem_arg.addr, R_MEMARG_ADDR, in, ud);
            break;
        case ST_IR_PHI:
            ST_forrange(0, in->phi.values.count) cb(&in->phi.values.items[i], R_PHI, in, ud);
            break;
        case ST_IR_LOAD:
            cb(&in->load.addr, R_LOAD_ADDR, in, ud);
            break;
        case ST_IR_STORE:
            cb(&in->store.addr, R_STORE_ADDR, in, ud);
            cb(&in->store.v, R_STORE_VAL, in, ud);
            break;
        case ST_IR_ADDR:
            cb(&in->addr.base, R_ADDR_BASE, in, ud);
            if (in->addr.index)
                cb(&in->addr.index, R_ADDR_INDEX, in, ud);
            break;
        case ST_IR_INLINE_ASM:
            ST_forrange(0, in->inline_asm.refs.count)
                cb(&in->inline_asm.refs.items[i], R_ASM_REF, in, ud);
            break;
        case ST_IR_MEMSET_ZERO:
            cb(&in->memset_.addr, R_MEMSET_ADDR, in, ud);
            break;
        default:
            break;
    }
}

static void ST_opr_term(ST_ir_block_t *b, ST_opr_cb cb, void *ud) {
    if (b->term.kind == ST_IR_TERM_COND_BR)
        cb(&b->term.cond, R_VAL, NULL, ud);
    if (b->term.kind == ST_IR_TERM_RET)
        ST_forrange(0, b->term.rets.count) cb(&b->term.rets.items[i], R_VAL, NULL, ud);
}

static void ST_opr_all(ST_ir_fn_t *fn, ST_opr_cb cb, void *ud) {
    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in; in = in->next)
            if (!in->removed)
                ST_opr_each(in, cb, ud);
        ST_opr_term(b, cb, ud);
    }
}

static b8 ST_is_ptr_ty(ST_ty_t *t) {
    return t && t->kind == ST_TY_PTR;
}

static u32 ST_acc_size(ST_ty_t *ty) {
    return ty && ty->size ? ty->size : 8;
}

static b8 ST_size_ok(u32 s) {
    return s == 1 || s == 2 || s == 4 || s == 8;
}

static u32 ST_alloca_size(ST_ir_inst_t *a) {
    return a->alloca_.size ? a->alloca_.size : 8;
}

typedef enum { ACC_LOAD, ACC_STORE, ACC_MEMSET, ACC_MEMARG } ST_acc_kind_t;

typedef struct {
    u32 alloca_id;
    ST_acc_kind_t kind;
    i64 off;
    u32 size;
    b8 known;
} ST_acc_t;

struct ST_alias_t {
    ST_arena_t *arena;
    b8 owns_arena;
    ST_ir_module_t *m;
    ST_ir_fn_t *fn;
    u32 n;

    u8 *state;
    ST_ir_inst_t **obj;
    i64 *off;
    b8 *off_known;

    b8 *escaped;
    b8 *bad;
    u32 *reads;
    u32 *writes;

    ST_acc_t *accs;
    u32 n_accs, cap_accs;

    b8 *g_escaped;
    b8 scanned;

    ST_opt_stats_t *stats;
};

static i32 ST_global_index(ST_ir_module_t *m, ST_string_t name) {
    ST_ir_global_var_t *g = ST_ir_module_find_global(m, name);
    if (!g)
        return -1;
    return (i32)(g - m->globals.items);
}

static ST_alias_t *ST_alias_build_ex(ST_arena_t *arena, ST_ir_module_t *m, ST_ir_fn_t *fn,
                                     b8 *g_escaped, ST_opt_stats_t *stats) {
    ST_alias_t *a = ST_zalloc(arena, sizeof(*a));
    a->arena = arena;
    a->m = m;
    a->fn = fn;
    a->n = fn->next_value_id + 1;
    a->state = ST_zalloc(arena, (u64)a->n * sizeof(*a->state));
    a->obj = ST_zalloc(arena, (u64)a->n * sizeof(*a->obj));
    a->off = ST_zalloc(arena, (u64)a->n * sizeof(*a->off));
    a->off_known = ST_zalloc(arena, (u64)a->n * sizeof(*a->off_known));
    a->escaped = ST_zalloc(arena, (u64)a->n * sizeof(*a->escaped));
    a->bad = ST_zalloc(arena, (u64)a->n * sizeof(*a->bad));
    a->reads = ST_zalloc(arena, (u64)a->n * sizeof(*a->reads));
    a->writes = ST_zalloc(arena, (u64)a->n * sizeof(*a->writes));
    a->g_escaped = g_escaped;
    a->stats = stats;
    return a;
}

static void ST_aa_scan(ST_alias_t *a);

ST_alias_t *ST_alias_build(ST_ir_module_t *m, ST_ir_fn_t *fn) {
    ST_arena_t *arena = ST_arena_alloc();
    ST_alias_t *a = ST_alias_build_ex(arena, m, fn, NULL, NULL);
    a->owns_arena = 1;
    ST_aa_scan(a);
    return a;
}

void ST_alias_free(ST_alias_t *a) {
    if (a && a->owns_arena)
        ST_arena_free(a->arena);
}

static void ST_aa_resolve(ST_alias_t *a, ST_ir_inst_t *v) {
    u32 id = v->id;
    if (id >= a->n)
        return;
    if (a->state[id] == 2)
        return;
    if (a->state[id] == 1) {
        a->obj[id] = v;
        a->off[id] = 0;
        a->off_known[id] = 1;
        a->state[id] = 2;
        return;
    }
    a->state[id] = 1;

    ST_ir_inst_t *obj = v;
    i64 off = 0;
    b8 known = 1;
    switch (v->kind) {
        case ST_IR_ALLOCA:
        case ST_IR_GLOBAL_ADDR:
            break;
        case ST_IR_ADDR: {
            ST_ir_inst_t *base = v->addr.base;
            if (base && base->id < a->n) {
                ST_aa_resolve(a, base);
                obj = a->obj[base->id];
                off = a->off[base->id];
                known = a->off_known[base->id];
            }
            if (v->addr.index) {
                if (v->addr.index->kind == ST_IR_CONST_INT) {
                    i64 sc = v->addr.scale ? (i64)v->addr.scale : 1;
                    off += v->addr.index->const_int * sc;
                } else
                    known = 0;
            }
            off += v->addr.offset;
        } break;
        case ST_IR_CAST: {
            ST_ir_inst_t *src = v->cast.v;
            if (src && src->id < a->n && ST_is_ptr_ty(v->ty) && ST_is_ptr_ty(src->ty)) {
                ST_aa_resolve(a, src);
                obj = a->obj[src->id];
                off = a->off[src->id];
                known = a->off_known[src->id];
            }
        } break;
        default:
            break;
    }
    a->obj[id] = obj;
    a->off[id] = off;
    a->off_known[id] = known;
    a->state[id] = 2;
}

typedef struct {
    ST_ir_inst_t *obj;
    i64 off;
    b8 off_known;
    u32 size;
    b8 sized;
} ST_loc_t;

static ST_loc_t ST_aa_loc(ST_alias_t *a, ST_ir_inst_t *addr, u32 size, b8 sized) {
    ST_loc_t l = {0};
    ST_aa_resolve(a, addr);
    l.obj = a->obj[addr->id];
    l.off = a->off[addr->id];
    l.off_known = a->off_known[addr->id];
    l.size = size;
    l.sized = sized;
    if (!sized)
        l.off_known = 0;
    return l;
}

static b8 ST_loc_is_alloca(ST_loc_t *l) {
    return l->obj->kind == ST_IR_ALLOCA;
}
static b8 ST_loc_is_global(ST_loc_t *l) {
    return l->obj->kind == ST_IR_GLOBAL_ADDR;
}

static b8 ST_loc_is_known(ST_loc_t *l) {
    return ST_loc_is_alloca(l) || ST_loc_is_global(l);
}

static b8 ST_aa_global_escaped(ST_alias_t *a, ST_ir_inst_t *gaddr) {
    if (!a->g_escaped)
        return 1;
    i32 gi = ST_global_index(a->m, gaddr->global_name);
    if (gi < 0)
        return 1;
    return a->g_escaped[gi];
}

static b8 ST_aa_obj_escaped(ST_alias_t *a, ST_ir_inst_t *obj) {
    if (obj->kind == ST_IR_ALLOCA)
        return obj->id >= a->n ? 1 : a->escaped[obj->id];
    if (obj->kind == ST_IR_GLOBAL_ADDR)
        return ST_aa_global_escaped(a, obj);
    return 1;
}

static ST_alias_result_t ST_range_rel(i64 ao, u32 asz, i64 bo, u32 bsz) {
    if (ao == bo && asz == bsz)
        return ST_ALIAS_MUST;
    if (ao + (i64)asz <= bo || bo + (i64)bsz <= ao)
        return ST_ALIAS_NO;
    return ST_ALIAS_PARTIAL;
}

static ST_alias_result_t ST_aa_alias_raw(ST_alias_t *a, ST_loc_t *x, ST_loc_t *y) {
    b8 xa = ST_loc_is_alloca(x), ya = ST_loc_is_alloca(y);
    b8 xg = ST_loc_is_global(x), yg = ST_loc_is_global(y);
    b8 same_obj = 0;

    if (xa && ya)
        same_obj = x->obj == y->obj;
    else if (xg && yg)
        same_obj = ST_string_eq(x->obj->global_name, y->obj->global_name);
    else if (!xa && !xg && !ya && !yg)
        same_obj = x->obj == y->obj;
    else if ((xa && yg) || (xg && ya))
        return ST_ALIAS_NO;
    else {

        ST_ir_inst_t *known = (xa || xg) ? x->obj : y->obj;
        return ST_aa_obj_escaped(a, known) ? ST_ALIAS_MAY : ST_ALIAS_NO;
    }

    if (!same_obj) {

        if (!xa && !xg)
            return ST_ALIAS_MAY;
        return ST_ALIAS_NO;
    }
    if (!x->off_known || !y->off_known || !x->sized || !y->sized)
        return ST_ALIAS_MAY;
    return ST_range_rel(x->off, x->size, y->off, y->size);
}

static ST_alias_result_t ST_aa_alias(ST_alias_t *a, ST_loc_t *x, ST_loc_t *y) {
    ST_alias_result_t r = ST_aa_alias_raw(a, x, y);
    if (a->stats) {
        a->stats->alias_queries++;
        switch (r) {
            case ST_ALIAS_NO:
                a->stats->alias_no++;
                break;
            case ST_ALIAS_MAY:
                a->stats->alias_may++;
                break;
            case ST_ALIAS_PARTIAL:
                a->stats->alias_partial++;
                break;
            case ST_ALIAS_MUST:
                a->stats->alias_must++;
                break;
        }
    }
    return r;
}

ST_alias_result_t ST_alias_query(ST_alias_t *a, ST_ir_inst_t *pa, u32 a_size, ST_ir_inst_t *pb,
                                 u32 b_size) {
    ST_loc_t x = ST_aa_loc(a, pa, a_size, a_size != 0);
    ST_loc_t y = ST_aa_loc(a, pb, b_size, b_size != 0);
    return ST_aa_alias(a, &x, &y);
}

b8 ST_alias_alloca_escapes(ST_alias_t *a, ST_ir_inst_t *alloca_inst) {
    return ST_aa_obj_escaped(a, alloca_inst);
}

static void ST_aa_mark_escape(ST_alias_t *a, ST_ir_inst_t *obj) {
    if (obj->kind == ST_IR_ALLOCA) {
        if (obj->id < a->n)
            a->escaped[obj->id] = 1;
    } else if (obj->kind == ST_IR_GLOBAL_ADDR && a->g_escaped) {
        i32 gi = ST_global_index(a->m, obj->global_name);
        if (gi >= 0)
            a->g_escaped[gi] = 1;
    }
}

static void ST_aa_add_acc(ST_alias_t *a, ST_ir_inst_t *alloca_inst, ST_acc_kind_t kind, i64 off,
                          u32 size, b8 known) {
    if (a->n_accs == a->cap_accs) {
        u32 nc = a->cap_accs ? a->cap_accs * 2 : 64;
        ST_acc_t *na = ST_arena_push(a->arena, sizeof(*na) * (u64)nc);
        if (a->n_accs)
            memcpy(na, a->accs, sizeof(*na) * (u64)a->n_accs);
        a->accs = na;
        a->cap_accs = nc;
    }
    ST_acc_t *c = &a->accs[a->n_accs++];
    c->alloca_id = alloca_inst->id;
    c->kind = kind;
    c->off = off;
    c->size = size;
    c->known = known;
    if (!known)
        a->bad[alloca_inst->id] = 1;
    if (kind == ACC_LOAD || kind == ACC_MEMARG)
        a->reads[alloca_inst->id]++;
    else
        a->writes[alloca_inst->id]++;
}

static u32 ST_acc_width(ST_ir_inst_t *user, ST_ir_inst_t *obj, ST_ir_inst_t *addr_operand,
                        ST_ty_t *ty) {
    u32 sz = ST_acc_size(ty);
    if (obj->kind == ST_IR_ALLOCA && addr_operand == obj && sz < 8 && ST_size_ok(sz)) {
        u32 as = ST_alloca_size(obj);
        sz = as < 8 ? as : 8;
    }
    (void)user;
    return sz;
}

static void ST_aa_scan_cb(ST_ir_inst_t **slot, int role, ST_ir_inst_t *user, void *ud) {
    ST_alias_t *a = ud;
    ST_ir_inst_t *op = *slot;
    if (!op || op->id >= a->n)
        return;
    ST_aa_resolve(a, op);
    ST_ir_inst_t *obj = a->obj[op->id];
    if (obj->kind != ST_IR_ALLOCA && obj->kind != ST_IR_GLOBAL_ADDR)
        return;
    b8 is_alloca = obj->kind == ST_IR_ALLOCA;
    i64 off = a->off[op->id];
    b8 off_known = a->off_known[op->id];

    switch (role) {
        case R_LOAD_ADDR: {
            if (!is_alloca)
                return;
            u32 sz = ST_acc_width(user, obj, op, user->ty);
            ST_aa_add_acc(a, obj, ACC_LOAD, off, sz, off_known && ST_size_ok(ST_acc_size(user->ty)));
        } return;
        case R_STORE_ADDR: {
            if (!is_alloca)
                return;
            ST_ty_t *sty = user->ty;
            u32 sz = ST_acc_width(user, obj, op, sty);
            ST_aa_add_acc(a, obj, ACC_STORE, off, sz, off_known && ST_size_ok(ST_acc_size(sty)));
        } return;
        case R_MEMSET_ADDR:
            if (is_alloca)
                ST_aa_add_acc(a, obj, ACC_MEMSET, off, user->memset_.size, off_known);
            return;
        case R_MEMARG_ADDR:
            if (is_alloca) {
                u32 sz = ST_acc_size(user->mem_arg.agg_ty);
                sz = (sz + 7u) & ~7u;
                ST_aa_add_acc(a, obj, ACC_MEMARG, off, sz, off_known);
            }
            return;
        case R_ADDR_BASE:
            return;
        case R_CAST:
            if (ST_is_ptr_ty(user->ty) && ST_is_ptr_ty(op->ty))
                return;
            break;
        default:
            break;
    }
    ST_aa_mark_escape(a, obj);
}

static void ST_aa_scan(ST_alias_t *a) {
    if (a->scanned)
        return;
    a->scanned = 1;
    ST_opr_all(a->fn, ST_aa_scan_cb, a);
}

typedef struct {
    ST_ir_fn_t *fn;
    b8 *in_fn;
    b8 ok;
    ST_ir_inst_t *cur;
    ST_ir_block_t *cur_block;
} ST_verify_t;

static void ST_verify_cb(ST_ir_inst_t **slot, int role, ST_ir_inst_t *user, void *ud) {
    (void)role;
    ST_verify_t *v = ud;
    ST_ir_inst_t *op = *slot;
    if (!op) {
        if (role == R_ADDR_INDEX)
            return;
        fprintf(stderr, "opt verify: '" ST_sv_fmt "': null operand (user v%u kind %d)\n",
                ST_sv_args(v->fn->name), user ? user->id : 0, user ? (int)user->kind : -1);
        v->ok = 0;
        return;
    }
    if (op->removed || op->repl) {
        fprintf(stderr, "opt verify: '" ST_sv_fmt "': v%u uses removed value v%u\n",
                ST_sv_args(v->fn->name), user ? user->id : 0, op->id);
        v->ok = 0;
        return;
    }
    if (!op->block || op->block->id >= v->fn->next_block_id || !v->in_fn[op->block->id]) {
        fprintf(stderr,
                "opt verify: '" ST_sv_fmt "': v%u uses v%u which lives in a block that is gone\n",
                ST_sv_args(v->fn->name), user ? user->id : 0, op->id);
        v->ok = 0;
    }
}

static b8 ST_opt_verify_fn(ST_arena_t *arena, ST_ir_fn_t *fn) {
    ST_verify_t v = {.fn = fn, .ok = 1};
    v.in_fn = ST_zalloc(arena, fn->next_block_id + 1);
    ST_forrange(0, fn->blocks.count) v.in_fn[fn->blocks.items[i]->id] = 1;

    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in; in = in->next) {
            if (in->removed) {
                fprintf(stderr, "opt verify: '" ST_sv_fmt "': removed v%u still linked\n",
                        ST_sv_args(fn->name), in->id);
                v.ok = 0;
            }
            if (in->block != b) {
                fprintf(stderr, "opt verify: '" ST_sv_fmt "': v%u has the wrong block\n",
                        ST_sv_args(fn->name), in->id);
                v.ok = 0;
            }
            if (in->kind == ST_IR_PHI) {
                if (in->phi.values.count != in->phi.preds.count) {
                    fprintf(stderr, "opt verify: '" ST_sv_fmt "': phi v%u has %u values, %u preds\n",
                            ST_sv_args(fn->name), in->id, in->phi.values.count,
                            in->phi.preds.count);
                    v.ok = 0;
                }
                ST_forrange(0, in->phi.preds.count) {
                    ST_ir_block_t *p = in->phi.preds.items[i];
                    b8 found = 0;
                    for (u32 k = 0; k < b->preds.count; k++)
                        if (b->preds.items[k] == p)
                            found = 1;
                    if (!found || !v.in_fn[p->id]) {
                        fprintf(stderr,
                                "opt verify: '" ST_sv_fmt
                                "': phi v%u has incoming block .bb%u that is not a predecessor\n",
                                ST_sv_args(fn->name), in->id, p->id);
                        v.ok = 0;
                    }
                }
            }
            ST_opr_each(in, ST_verify_cb, &v);
        }
        ST_opr_term(b, ST_verify_cb, &v);
        if (b->term.kind == ST_IR_TERM_BR || b->term.kind == ST_IR_TERM_COND_BR) {
            ST_ir_block_t *succ[2] = {b->term.t_block,
                                      b->term.kind == ST_IR_TERM_COND_BR ? b->term.f_block : NULL};
            for (u32 s = 0; s < 2; s++) {
                if (!succ[s])
                    continue;
                if (!v.in_fn[succ[s]->id]) {
                    fprintf(stderr, "opt verify: '" ST_sv_fmt "': .bb%u branches to a removed block\n",
                            ST_sv_args(fn->name), b->id);
                    v.ok = 0;
                }
            }
        }
    }
    return v.ok;
}

typedef struct {
    ST_ir_inst_t *old_, *new_;
} ST_replace_t;

static void ST_replace_cb(ST_ir_inst_t **slot, int role, ST_ir_inst_t *user, void *ud) {
    (void)role;
    (void)user;
    ST_replace_t *r = ud;
    if (*slot == r->old_)
        *slot = r->new_;
}

static void ST_opt_replace_uses(ST_ir_fn_t *fn, ST_ir_inst_t *old_, ST_ir_inst_t *new_) {
    ST_replace_t r = {old_, new_};
    ST_opr_all(fn, ST_replace_cb, &r);
}

static void ST_canon_cb(ST_ir_inst_t **slot, int role, ST_ir_inst_t *user, void *ud) {
    (void)role;
    (void)user;
    (void)ud;
    while (*slot && (*slot)->repl)
        *slot = (*slot)->repl;
}

static void ST_opt_canonicalize(ST_ir_fn_t *fn) {
    ST_opr_all(fn, ST_canon_cb, NULL);
}

static void ST_opt_remove_inst(ST_ir_inst_t *in) {
    ST_ir_inst_remove(in);
}

static void ST_opt_remove_edge(ST_ir_block_t *from, ST_ir_block_t *to) {
    for (u32 i = 0; i < to->preds.count; i++) {
        if (to->preds.items[i] != from)
            continue;
        for (u32 k = i; k + 1 < to->preds.count; k++)
            to->preds.items[k] = to->preds.items[k + 1];
        to->preds.count--;
        break;
    }
    for (ST_ir_inst_t *in = to->first; in; in = in->next) {
        if (in->removed || in->kind != ST_IR_PHI)
            continue;
        for (u32 i = 0; i < in->phi.preds.count; i++) {
            if (in->phi.preds.items[i] != from)
                continue;
            for (u32 k = i; k + 1 < in->phi.preds.count; k++) {
                in->phi.preds.items[k] = in->phi.preds.items[k + 1];
                in->phi.values.items[k] = in->phi.values.items[k + 1];
            }
            in->phi.preds.count--;
            in->phi.values.count--;
            break;
        }
    }
}

static u32 ST_block_succs(ST_ir_block_t *b, ST_ir_block_t **out) {
    switch (b->term.kind) {
        case ST_IR_TERM_BR:
            out[0] = b->term.t_block;
            return 1;
        case ST_IR_TERM_COND_BR:
            out[0] = b->term.t_block;
            out[1] = b->term.f_block;
            return 2;
        default:
            return 0;
    }
}

static b8 ST_opt_fold_branches(ST_ir_fn_t *fn, ST_opt_stats_t *st) {
    b8 changed = 0;
    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        if (b->term.kind != ST_IR_TERM_COND_BR || !b->term.cond)
            continue;
        ST_ir_inst_t *c = b->term.cond;
        if (c->kind != ST_IR_CONST_INT)
            continue;
        ST_ir_block_t *taken = c->const_int ? b->term.t_block : b->term.f_block;
        ST_ir_block_t *other = c->const_int ? b->term.f_block : b->term.t_block;
        ST_opt_remove_edge(b, other);
        b->term.kind = ST_IR_TERM_BR;
        b->term.t_block = taken;
        b->term.f_block = NULL;
        b->term.cond = NULL;
        st->branches_folded++;
        changed = 1;
    }
    return changed;
}

static b8 ST_opt_remove_unreachable(ST_arena_t *arena, ST_ir_fn_t *fn, ST_opt_stats_t *st) {
    u32 nb = fn->blocks.count;
    if (!nb)
        return 0;
    b8 *reach = ST_zalloc(arena, fn->next_block_id + 1);
    ST_ir_block_t **stack = ST_zalloc(arena, sizeof(*stack) * (u64)(nb + 1));
    u32 sp = 0;
    ST_ir_block_t *entry = fn->entry ? fn->entry : fn->blocks.items[0];
    reach[entry->id] = 1;
    stack[sp++] = entry;
    while (sp) {
        ST_ir_block_t *b = stack[--sp];
        ST_ir_block_t *succ[2];
        u32 n = ST_block_succs(b, succ);
        for (u32 i = 0; i < n; i++) {
            if (!reach[succ[i]->id]) {
                reach[succ[i]->id] = 1;
                if (sp < nb)
                    stack[sp++] = succ[i];
            }
        }
    }

    b8 any = 0;
    ST_forrange(0, nb) if (!reach[fn->blocks.items[i]->id]) any = 1;
    if (!any)
        return 0;

    ST_forrange(0, nb) {
        ST_ir_block_t *b = fn->blocks.items[i];
        if (!reach[b->id])
            continue;
        for (u32 k = b->preds.count; k > 0; k--) {
            ST_ir_block_t *p = b->preds.items[k - 1];
            if (reach[p->id])
                continue;
            ST_opt_remove_edge(p, b);
        }
    }

    u32 w = 0;
    ST_forrange(0, nb) {
        ST_ir_block_t *b = fn->blocks.items[i];
        if (reach[b->id]) {
            fn->blocks.items[w++] = b;
            continue;
        }
        for (ST_ir_inst_t *in = b->first; in; in = in->next)
            in->removed = 1;
        st->blocks_removed++;
    }
    fn->blocks.count = w;
    return 1;
}

static b8 ST_opt_simplify_phis(ST_ir_fn_t *fn, ST_opt_stats_t *st) {
    b8 changed = 0;
    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in;) {
            ST_ir_inst_t *next = in->next;
            if (!in->removed && in->kind == ST_IR_PHI && in->phi.values.count) {
                ST_ir_inst_t *same = NULL;
                b8 trivial = 1;
                for (u32 k = 0; k < in->phi.values.count; k++) {
                    ST_ir_inst_t *v = in->phi.values.items[k];
                    if (v == in || v == same)
                        continue;
                    if (same) {
                        trivial = 0;
                        break;
                    }
                    same = v;
                }
                if (trivial && same) {
                    ST_opt_replace_uses(fn, in, same);
                    in->repl = same;
                    ST_opt_remove_inst(in);
                    st->phis_simplified++;
                    changed = 1;
                }
            }
            in = next;
        }
    }
    return changed;
}

static b8 ST_opt_inst_is_removable(ST_alias_t *aa, ST_ir_inst_t *in) {
    switch (in->kind) {
        case ST_IR_CONST_INT:
        case ST_IR_CONST_FLOAT:
        case ST_IR_CONST_STRING:
        case ST_IR_CONST_TINFO:
        case ST_IR_ADD:
        case ST_IR_SUB:
        case ST_IR_MUL:
        case ST_IR_FADD:
        case ST_IR_FSUB:
        case ST_IR_FMUL:
        case ST_IR_FDIV:
        case ST_IR_NEG:
        case ST_IR_FNEG:
        case ST_IR_AND:
        case ST_IR_OR:
        case ST_IR_XOR:
        case ST_IR_SHL:
        case ST_IR_LSHR:
        case ST_IR_ASHR:
        case ST_IR_NOT:
        case ST_IR_ICMP_EQ:
        case ST_IR_ICMP_NE:
        case ST_IR_ICMP_SLT:
        case ST_IR_ICMP_SLE:
        case ST_IR_ICMP_SGT:
        case ST_IR_ICMP_SGE:
        case ST_IR_ICMP_ULT:
        case ST_IR_ICMP_ULE:
        case ST_IR_ICMP_UGT:
        case ST_IR_ICMP_UGE:
        case ST_IR_FCMP_EQ:
        case ST_IR_FCMP_NE:
        case ST_IR_FCMP_LT:
        case ST_IR_FCMP_LE:
        case ST_IR_FCMP_GT:
        case ST_IR_FCMP_GE:
        case ST_IR_CAST:
        case ST_IR_EXTRACT_OP:
        case ST_IR_PHI:
        case ST_IR_ALLOCA:
        case ST_IR_ADDR:
        case ST_IR_GLOBAL_ADDR:
            return 1;
        case ST_IR_SDIV:
        case ST_IR_UDIV:
        case ST_IR_SREM:
        case ST_IR_UREM:
            return in->bin.r && in->bin.r->kind == ST_IR_CONST_INT && in->bin.r->const_int != 0 &&
                   in->bin.r->const_int != -1;
        case ST_IR_LOAD: {
            ST_aa_resolve(aa, in->load.addr);
            ST_ir_inst_t *obj = aa->obj[in->load.addr->id];
            return obj->kind == ST_IR_ALLOCA || obj->kind == ST_IR_GLOBAL_ADDR;
        }

        default:
            return 0;
    }
}

typedef struct {
    ST_arena_t *arena;
    u8 *marked;
    ST_ir_inst_t **stack;
    u32 sp, cap;
    u32 n;
} ST_mark_t;

static void ST_mark_push(ST_mark_t *mk, ST_ir_inst_t *in) {
    if (!in || in->id >= mk->n || mk->marked[in->id])
        return;
    mk->marked[in->id] = 1;
    ST_VEC_PUSH(mk->arena, mk->stack, mk->sp, mk->cap, in);
}

static void ST_mark_cb(ST_ir_inst_t **slot, int role, ST_ir_inst_t *user, void *ud) {
    (void)role;
    (void)user;
    ST_mark_push(ud, *slot);
}

static b8 ST_opt_dce(ST_arena_t *arena, ST_ir_fn_t *fn, ST_ir_module_t *m, ST_opt_stats_t *st) {
    ST_alias_t *aa = ST_alias_build_ex(arena, m, fn, NULL, NULL);
    ST_mark_t mk = {0};
    mk.arena = arena;
    mk.n = fn->next_value_id + 1;
    mk.marked = ST_zalloc(arena, mk.n);

    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in; in = in->next)
            if (!in->removed && !ST_opt_inst_is_removable(aa, in))
                ST_mark_push(&mk, in);
        ST_opr_term(b, ST_mark_cb, &mk);
    }
    while (mk.sp) {
        ST_ir_inst_t *in = mk.stack[--mk.sp];
        ST_opr_each(in, ST_mark_cb, &mk);
    }

    b8 changed = 0;
    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in;) {
            ST_ir_inst_t *next = in->next;
            if (!in->removed && in->id < mk.n && !mk.marked[in->id]) {
                ST_opt_remove_inst(in);
                st->insts_removed++;
                changed = 1;
            }
            in = next;
        }
    }
    return changed;
}

static b8 ST_dse_write_only(ST_alias_t *aa, ST_ir_fn_t *fn, ST_opt_stats_t *st) {
    b8 changed = 0;
    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in;) {
            ST_ir_inst_t *next = in->next;
            if (!in->removed && (in->kind == ST_IR_STORE || in->kind == ST_IR_MEMSET_ZERO)) {
                ST_ir_inst_t *addr = in->kind == ST_IR_STORE ? in->store.addr : in->memset_.addr;
                ST_aa_resolve(aa, addr);
                ST_ir_inst_t *obj = aa->obj[addr->id];
                if (obj->kind == ST_IR_ALLOCA && !aa->escaped[obj->id] && aa->reads[obj->id] == 0) {
                    if (in->kind == ST_IR_STORE)
                        st->stores_dead_alloca++;
                    else
                        st->memsets_removed++;
                    ST_opt_remove_inst(in);
                    changed = 1;
                }
            }
            in = next;
        }
    }
    return changed;
}

typedef struct {
    ST_alias_t *aa;
    ST_ir_fn_t *fn;
    u32 n_slots;
    i64 *s_off;
    u32 *s_size;
    u32 *first;
    u32 *count;
    b8 *tracked;
    u32 words;
} ST_slots_t;

static int ST_acc_cmp(const void *x, const void *y) {
    const ST_acc_t *a = x, *b = y;
    if (a->alloca_id != b->alloca_id)
        return a->alloca_id < b->alloca_id ? -1 : 1;
    return 0;
}

static b8 ST_ranges_overlap(i64 ao, u32 asz, i64 bo, u32 bsz) {
    return !(ao + (i64)asz <= bo || bo + (i64)bsz <= ao);
}

static void ST_slots_build(ST_slots_t *s, ST_ir_module_t *m) {
    ST_alias_t *aa = s->aa;
    u32 n = aa->n;
    s->first = ST_zalloc(aa->arena, (u64)n * sizeof(u32));
    s->count = ST_zalloc(aa->arena, (u64)n * sizeof(u32));
    s->tracked = ST_zalloc(aa->arena, n);

    if (aa->n_accs)
        qsort(aa->accs, aa->n_accs, sizeof(*aa->accs), ST_acc_cmp);

    ST_ir_inst_t **by_id = ST_zalloc(aa->arena, (u64)n * sizeof(*by_id));
    ST_forrange(0, s->fn->blocks.count) {
        for (ST_ir_inst_t *in = s->fn->blocks.items[i]->first; in; in = in->next)
            if (!in->removed && in->kind == ST_IR_ALLOCA && in->id < n)
                by_id[in->id] = in;
    }
    (void)m;

    u32 cap = 0;
    for (u32 i = 0; i < aa->n_accs;) {
        u32 aid = aa->accs[i].alloca_id;
        u32 j = i;
        while (j < aa->n_accs && aa->accs[j].alloca_id == aid)
            j++;
        ST_ir_inst_t *al = by_id[aid];
        b8 ok = al && !aa->escaped[aid] && !aa->bad[aid] && aa->writes[aid] > 0;
        i64 asz = al ? (i64)ST_alloca_size(al) : 0;

        i64 loff[64];
        u32 lsz[64];
        u32 nl = 0;
        for (u32 k = i; ok && k < j; k++) {
            ST_acc_t *c = &aa->accs[k];
            if (c->kind != ACC_LOAD && c->kind != ACC_STORE)
                continue;
            if (c->off < 0 || c->off + (i64)c->size > asz) {
                ok = 0;
                break;
            }
            b8 dup = 0;
            for (u32 q = 0; q < nl; q++)
                if (loff[q] == c->off && lsz[q] == c->size)
                    dup = 1;
            if (dup)
                continue;
            if (nl == 64) {
                ok = 0;
                break;
            }
            loff[nl] = c->off;
            lsz[nl] = c->size;
            nl++;
        }
        for (u32 a = 0; ok && a < nl; a++)
            for (u32 b = a + 1; b < nl; b++)
                if (ST_ranges_overlap(loff[a], lsz[a], loff[b], lsz[b]))
                    ok = 0;
        for (u32 k = i; ok && k < j; k++) {
            ST_acc_t *c = &aa->accs[k];
            if (c->kind != ACC_MEMSET && c->kind != ACC_MEMARG)
                continue;
            if (c->off < 0 || c->off + (i64)c->size > asz) {
                ok = 0;
                break;
            }
            for (u32 q = 0; q < nl; q++) {
                if (!ST_ranges_overlap(loff[q], lsz[q], c->off, c->size))
                    continue;
                if (!(c->off <= loff[q] && loff[q] + (i64)lsz[q] <= c->off + (i64)c->size))
                    ok = 0;
            }
        }
        if (ok && nl) {
            if (s->n_slots + nl > cap) {
                u32 ncap = (s->n_slots + nl) * 2;
                i64 *no = ST_arena_push(aa->arena, sizeof(i64) * (u64)ncap);
                u32 *nsz = ST_arena_push(aa->arena, sizeof(u32) * (u64)ncap);
                if (s->n_slots) {
                    memcpy(no, s->s_off, sizeof(i64) * (u64)s->n_slots);
                    memcpy(nsz, s->s_size, sizeof(u32) * (u64)s->n_slots);
                }
                s->s_off = no;
                s->s_size = nsz;
                cap = ncap;
            }
            s->first[aid] = s->n_slots;
            s->count[aid] = nl;
            s->tracked[aid] = 1;
            for (u32 q = 0; q < nl; q++) {
                s->s_off[s->n_slots + q] = loff[q];
                s->s_size[s->n_slots + q] = lsz[q];
            }
            s->n_slots += nl;
        }
        i = j;
    }
    s->words = (s->n_slots + 63u) / 64u;
}

static i32 ST_slot_find(ST_slots_t *s, u32 aid, i64 off, u32 size) {
    for (u32 q = 0; q < s->count[aid]; q++) {
        u32 si = s->first[aid] + q;
        if (s->s_off[si] == off && s->s_size[si] == size)
            return (i32)si;
    }
    return -1;
}

static inline b8 ST_bit_get(u64 *bs, u32 i) {
    return (bs[i >> 6] >> (i & 63)) & 1;
}
static inline void ST_bit_set(u64 *bs, u32 i) {
    bs[i >> 6] |= (u64)1 << (i & 63);
}
static inline void ST_bit_clr(u64 *bs, u32 i) {
    bs[i >> 6] &= ~((u64)1 << (i & 63));
}

static b8 ST_slots_target(ST_slots_t *s, ST_ir_inst_t *addr, ST_ir_inst_t **alloca_out, i64 *off) {
    ST_alias_t *aa = s->aa;
    ST_aa_resolve(aa, addr);
    ST_ir_inst_t *obj = aa->obj[addr->id];
    if (obj->kind != ST_IR_ALLOCA || obj->id >= aa->n || !s->tracked[obj->id])
        return 0;
    if (!aa->off_known[addr->id])
        return 0;
    *alloca_out = obj;
    *off = aa->off[addr->id];
    return 1;
}

static void ST_slots_read_span(ST_slots_t *s, ST_ir_inst_t *al, i64 off, u32 size, u64 *live) {
    for (u32 q = 0; q < s->count[al->id]; q++) {
        u32 si = s->first[al->id] + q;
        if (ST_ranges_overlap(s->s_off[si], s->s_size[si], off, size))
            ST_bit_set(live, si);
    }
}

static b8 ST_slots_walk(ST_slots_t *s, ST_ir_block_t *b, u64 *live, b8 remove, ST_opt_stats_t *st) {
    b8 changed = 0;
    for (ST_ir_inst_t *in = b->last; in;) {
        ST_ir_inst_t *prev = in->prev;
        if (in->removed) {
            in = prev;
            continue;
        }
        ST_ir_inst_t *al;
        i64 off;
        switch (in->kind) {
            case ST_IR_STORE: {
                if (!ST_slots_target(s, in->store.addr, &al, &off))
                    break;
                u32 w = ST_acc_width(in, al, in->store.addr, in->ty);
                i32 si = ST_slot_find(s, al->id, off, w);
                if (si < 0)
                    break;
                if (!ST_bit_get(live, (u32)si)) {
                    if (remove) {
                        ST_opt_remove_inst(in);
                        st->stores_dead_live++;
                        changed = 1;
                    }
                } else
                    ST_bit_clr(live, (u32)si);
            } break;
            case ST_IR_MEMSET_ZERO: {
                if (!ST_slots_target(s, in->memset_.addr, &al, &off))
                    break;
                b8 any_live = 0;
                for (u32 q = 0; q < s->count[al->id]; q++) {
                    u32 si = s->first[al->id] + q;
                    if (ST_ranges_overlap(s->s_off[si], s->s_size[si], off, in->memset_.size) &&
                        ST_bit_get(live, si))
                        any_live = 1;
                }
                if (!any_live && remove) {
                    ST_opt_remove_inst(in);
                    st->memsets_removed++;
                    changed = 1;
                    break;
                }
                for (u32 q = 0; q < s->count[al->id]; q++) {
                    u32 si = s->first[al->id] + q;
                    if (ST_ranges_overlap(s->s_off[si], s->s_size[si], off, in->memset_.size))
                        ST_bit_clr(live, si);
                }
            } break;
            case ST_IR_LOAD: {
                if (!ST_slots_target(s, in->load.addr, &al, &off))
                    break;
                u32 w = ST_acc_width(in, al, in->load.addr, in->ty);
                i32 si = ST_slot_find(s, al->id, off, w);
                if (si >= 0)
                    ST_bit_set(live, (u32)si);
            } break;
            case ST_IR_MEM_ARG: {
                if (!ST_slots_target(s, in->mem_arg.addr, &al, &off))
                    break;
                u32 sz = (ST_acc_size(in->mem_arg.agg_ty) + 7u) & ~7u;
                ST_slots_read_span(s, al, off, sz, live);
            } break;
            case ST_IR_CALL:
            case ST_IR_CALL_INDIRECT: {

                ST_ir_insts_t *args = in->kind == ST_IR_CALL ? &in->call.args : &in->call_ind.args;
                for (u32 k = 0; k < args->count; k++) {
                    ST_ir_inst_t *arg = args->items[k];
                    if (!arg || arg->kind != ST_IR_MEM_ARG)
                        continue;
                    if (!ST_slots_target(s, arg->mem_arg.addr, &al, &off))
                        continue;
                    u32 sz = (ST_acc_size(arg->mem_arg.agg_ty) + 7u) & ~7u;
                    ST_slots_read_span(s, al, off, sz, live);
                }
            } break;
            default:
                break;
        }
        in = prev;
    }
    return changed;
}

static b8 ST_dse_liveness(ST_alias_t *aa, ST_ir_fn_t *fn, ST_ir_module_t *m, ST_opt_stats_t *st) {
    ST_slots_t s = {.aa = aa, .fn = fn};
    ST_slots_build(&s, m);
    b8 changed = 0;
    if (s.n_slots) {
        u32 nb = fn->blocks.count;
        u32 W = s.words;
        u32 *bpos = ST_zalloc(aa->arena, (u64)(fn->next_block_id + 1) * sizeof(u32));
        ST_forrange(0, nb) bpos[fn->blocks.items[i]->id] = i;
        u64 *live_in = ST_zalloc(aa->arena, (u64)nb * W * sizeof(u64));
        u64 *cur = ST_zalloc(aa->arena, (u64)W * sizeof(u64));

        b8 again = 1;
        while (again) {
            again = 0;
            for (u32 bi = nb; bi > 0; bi--) {
                ST_ir_block_t *b = fn->blocks.items[bi - 1];
                memset(cur, 0, W * sizeof(u64));
                ST_ir_block_t *succ[2];
                u32 ns = ST_block_succs(b, succ);
                for (u32 k = 0; k < ns; k++) {
                    u64 *si = live_in + (size_t)bpos[succ[k]->id] * W;
                    for (u32 w = 0; w < W; w++)
                        cur[w] |= si[w];
                }
                ST_slots_walk(&s, b, cur, 0, st);
                u64 *mine = live_in + (size_t)(bi - 1) * W;
                if (memcmp(mine, cur, W * sizeof(u64)) != 0) {
                    memcpy(mine, cur, W * sizeof(u64));
                    again = 1;
                }
            }
        }
        for (u32 bi = 0; bi < nb; bi++) {
            ST_ir_block_t *b = fn->blocks.items[bi];
            memset(cur, 0, W * sizeof(u64));
            ST_ir_block_t *succ[2];
            u32 ns = ST_block_succs(b, succ);
            for (u32 k = 0; k < ns; k++) {
                u64 *si = live_in + (size_t)bpos[succ[k]->id] * W;
                for (u32 w = 0; w < W; w++)
                    cur[w] |= si[w];
            }
            if (ST_slots_walk(&s, b, cur, 1, st))
                changed = 1;
        }
    }
    return changed;
}

typedef struct {
    ST_ir_inst_t *inst;
    ST_loc_t loc;
} ST_pending_t;

static b8 ST_loc_contains(ST_loc_t *outer, ST_loc_t *inner) {
    return outer->off_known && inner->off_known && outer->sized && inner->sized &&
           outer->off <= inner->off && inner->off + (i64)inner->size <= outer->off + (i64)outer->size;
}

static void ST_pend_drop(ST_pending_t *p, u32 *n, u32 i) {
    p[i] = p[*n - 1];
    (*n)--;
}

static void ST_pend_read(ST_alias_t *aa, ST_pending_t *p, u32 *n, ST_loc_t *loc) {
    for (u32 i = 0; i < *n;) {
        if (ST_aa_alias(aa, &p[i].loc, loc) != ST_ALIAS_NO)
            ST_pend_drop(p, n, i);
        else
            i++;
    }
}

static void ST_pend_clobber(ST_alias_t *aa, ST_pending_t *p, u32 *n) {
    for (u32 i = 0; i < *n;) {
        ST_ir_inst_t *obj = p[i].loc.obj;
        if (obj->kind == ST_IR_ALLOCA && !aa->escaped[obj->id])
            i++;
        else
            ST_pend_drop(p, n, i);
    }
}

static b8 ST_dse_block_local(ST_alias_t *aa, ST_ir_fn_t *fn, ST_opt_stats_t *st) {
    b8 changed = 0;
    ST_pending_t *pend = NULL;
    u32 cap = 0;

    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        u32 n = 0;
        for (ST_ir_inst_t *in = b->first; in; in = in->next) {
            if (in->removed)
                continue;
            switch (in->kind) {
                case ST_IR_STORE: {
                    u32 raw = ST_acc_size(in->ty);
                    b8 ok = ST_size_ok(raw);
                    ST_aa_resolve(aa, in->store.addr);
                    ST_ir_inst_t *obj = aa->obj[in->store.addr->id];
                    u32 w = ST_acc_width(in, obj, in->store.addr, in->ty);
                    ST_loc_t loc = ST_aa_loc(aa, in->store.addr, w, ok);

                    if (!ST_loc_is_known(&loc) || !loc.off_known || !loc.sized)
                        break;
                    for (u32 k = 0; k < n;) {
                        if (ST_loc_contains(&loc, &pend[k].loc) &&
                            ST_aa_alias(aa, &pend[k].loc, &loc) != ST_ALIAS_NO) {
                            ST_opt_remove_inst(pend[k].inst);
                            st->stores_overwritten++;
                            changed = 1;
                            ST_pend_drop(pend, &n, k);
                        } else
                            k++;
                    }
                    ST_pending_t np = {.inst = in, .loc = loc};
                    ST_VEC_PUSH(aa->arena, pend, n, cap, np);
                } break;
                case ST_IR_MEMSET_ZERO: {
                    ST_loc_t loc = ST_aa_loc(aa, in->memset_.addr, in->memset_.size, 1);
                    for (u32 k = 0; k < n;) {
                        if (ST_loc_contains(&loc, &pend[k].loc) &&
                            ST_aa_alias(aa, &pend[k].loc, &loc) != ST_ALIAS_NO) {
                            ST_opt_remove_inst(pend[k].inst);
                            st->stores_overwritten++;
                            changed = 1;
                            ST_pend_drop(pend, &n, k);
                        } else
                            k++;
                    }
                } break;
                case ST_IR_LOAD: {
                    u32 raw = ST_acc_size(in->ty);
                    ST_aa_resolve(aa, in->load.addr);
                    ST_ir_inst_t *obj = aa->obj[in->load.addr->id];
                    u32 w = ST_acc_width(in, obj, in->load.addr, in->ty);
                    ST_loc_t loc = ST_aa_loc(aa, in->load.addr, w, ST_size_ok(raw));
                    ST_pend_read(aa, pend, &n, &loc);
                } break;
                case ST_IR_MEM_ARG: {
                    u32 sz = (ST_acc_size(in->mem_arg.agg_ty) + 7u) & ~7u;
                    ST_loc_t loc = ST_aa_loc(aa, in->mem_arg.addr, sz, 1);
                    ST_pend_read(aa, pend, &n, &loc);
                } break;
                case ST_IR_CALL:
                case ST_IR_CALL_INDIRECT: {
                    ST_ir_insts_t *args =
                        in->kind == ST_IR_CALL ? &in->call.args : &in->call_ind.args;
                    for (u32 k = 0; k < args->count; k++) {
                        ST_ir_inst_t *arg = args->items[k];
                        if (!arg || arg->kind != ST_IR_MEM_ARG)
                            continue;
                        u32 sz = (ST_acc_size(arg->mem_arg.agg_ty) + 7u) & ~7u;
                        ST_loc_t loc = ST_aa_loc(aa, arg->mem_arg.addr, sz, 1);
                        ST_pend_read(aa, pend, &n, &loc);
                    }
                    ST_pend_clobber(aa, pend, &n);
                } break;
                case ST_IR_INLINE_ASM:
                    ST_pend_clobber(aa, pend, &n);
                    break;
                default:
                    break;
            }
        }
    }
    return changed;
}

typedef struct {
    ST_loc_t loc;
    ST_ir_inst_t *val;
    ST_ty_t *ty;
} ST_avail_t;

static b8 ST_same_rep(ST_ty_t *a, ST_ty_t *b) {
    return a && b && a->kind == b->kind && a->size == b->size && a->is_signed == b->is_signed;
}

static void ST_avail_drop(ST_avail_t *a, u32 *n, u32 i) {
    a[i] = a[*n - 1];
    (*n)--;
}

static b8 ST_opt_forward_loads(ST_alias_t *aa, ST_ir_fn_t *fn, ST_opt_stats_t *st) {
    b8 changed = 0;
    ST_avail_t *av = NULL;
    u32 cap = 0;

    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        u32 n = 0;
        for (ST_ir_inst_t *in = b->first; in;) {
            ST_ir_inst_t *next = in->next;
            if (in->removed) {
                in = next;
                continue;
            }
            switch (in->kind) {
                case ST_IR_LOAD: {
                    u32 raw = ST_acc_size(in->ty);
                    ST_aa_resolve(aa, in->load.addr);
                    ST_ir_inst_t *obj = aa->obj[in->load.addr->id];
                    u32 w = ST_acc_width(in, obj, in->load.addr, in->ty);
                    ST_loc_t loc = ST_aa_loc(aa, in->load.addr, w, ST_size_ok(raw));
                    if (!ST_loc_is_known(&loc) || !loc.off_known || !loc.sized)
                        break;
                    ST_ir_inst_t *hit = NULL;
                    for (u32 k = n; k > 0; k--) {
                        ST_avail_t *e = &av[k - 1];
                        if (ST_aa_alias(aa, &e->loc, &loc) == ST_ALIAS_MUST &&
                            ST_same_rep(e->ty, in->ty)) {
                            hit = e->val;
                            break;
                        }
                    }
                    if (hit) {
                        while (hit->repl)
                            hit = hit->repl;
                        in->repl = hit;
                        ST_opt_remove_inst(in);
                        st->loads_forwarded++;
                        changed = 1;
                        break;
                    }
                    ST_avail_t na = {.loc = loc, .val = in, .ty = in->ty};
                    ST_VEC_PUSH(aa->arena, av, n, cap, na);
                } break;
                case ST_IR_STORE: {
                    u32 raw = ST_acc_size(in->ty);
                    ST_aa_resolve(aa, in->store.addr);
                    ST_ir_inst_t *obj = aa->obj[in->store.addr->id];
                    u32 w = ST_acc_width(in, obj, in->store.addr, in->ty);
                    ST_loc_t loc = ST_aa_loc(aa, in->store.addr, w, ST_size_ok(raw));
                    for (u32 k = 0; k < n;) {
                        if (ST_aa_alias(aa, &av[k].loc, &loc) != ST_ALIAS_NO)
                            ST_avail_drop(av, &n, k);
                        else
                            k++;
                    }
                    if (ST_loc_is_known(&loc) && loc.off_known && loc.sized && raw == 8 &&
                        in->store.v && ST_same_rep(in->ty, in->store.v->ty)) {
                        ST_avail_t na = {.loc = loc, .val = in->store.v, .ty = in->ty};
                        ST_VEC_PUSH(aa->arena, av, n, cap, na);
                    }
                } break;
                case ST_IR_MEMSET_ZERO: {
                    ST_loc_t loc = ST_aa_loc(aa, in->memset_.addr, in->memset_.size, 1);
                    for (u32 k = 0; k < n;) {
                        if (ST_aa_alias(aa, &av[k].loc, &loc) != ST_ALIAS_NO)
                            ST_avail_drop(av, &n, k);
                        else
                            k++;
                    }
                } break;
                case ST_IR_CALL:
                case ST_IR_CALL_INDIRECT:
                case ST_IR_INLINE_ASM:
                    for (u32 k = 0; k < n;) {
                        ST_ir_inst_t *obj = av[k].loc.obj;
                        if (obj->kind == ST_IR_ALLOCA && !aa->escaped[obj->id])
                            k++;
                        else
                            ST_avail_drop(av, &n, k);
                    }
                    break;
                default:
                    break;
            }
            in = next;
        }
    }
    return changed;
}

typedef struct {
    ST_arena_t *arena;
    ST_ir_module_t *m;
    ST_opt_stats_t *st;
    ST_ir_fn_t **work;
    u32 nwork, capwork;
    ST_ir_global_var_t **gwork;
    u32 ngwork, capgwork;
    u8 *str_used;
    u8 *tinfo_used;
    b8 *g_escaped;
} ST_mod_t;

static b8 ST_name_is_mangled(ST_string_t n) {
    for (u32 i = 0; i + 1 < n.len; i++)
        if (n.data[i] == '_' && n.data[i + 1] == '_')
            return 1;
    return 0;
}

static void ST_mod_mark_fn(ST_mod_t *c, ST_ir_fn_t *fn) {
    if (!fn || fn->opt_live)
        return;
    fn->opt_live = 1;
    ST_VEC_PUSH(c->arena, c->work, c->nwork, c->capwork, fn);
}

static void ST_mod_mark_global(ST_mod_t *c, ST_ir_global_var_t *g) {
    if (!g || g->opt_live)
        return;
    g->opt_live = 1;
    ST_VEC_PUSH(c->arena, c->gwork, c->ngwork, c->capgwork, g);
}

static void ST_mod_mark_name(ST_mod_t *c, ST_string_t name, b8 escape) {
    ST_ir_fn_t *fn = ST_ir_module_find_fn(c->m, name);
    if (fn)
        ST_mod_mark_fn(c, fn);
    ST_ir_global_var_t *g = ST_ir_module_find_global(c->m, name);
    if (g) {
        ST_mod_mark_global(c, g);
        if (escape && c->g_escaped)
            c->g_escaped[g - c->m->globals.items] = 1;
    }
}

static b8 ST_ident_char(u8 ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
           ch == '_' || ch == '$' || ch == '.';
}

static void ST_mod_scan_asm(ST_mod_t *c, ST_string_t tmpl) {
    u32 i = 0;
    while (i < tmpl.len) {
        if (!ST_ident_char(tmpl.data[i])) {
            i++;
            continue;
        }
        u32 j = i;
        while (j < tmpl.len && ST_ident_char(tmpl.data[j]))
            j++;
        ST_string_t tok = {.data = tmpl.data + i, .len = j - i};
        ST_mod_mark_name(c, tok, 1);

        u32 a = 0, e = tok.len;
        while (a < e && tok.data[a] == '.')
            a++;
        while (e > a && tok.data[e - 1] == '.')
            e--;
        if (a != 0 || e != tok.len) {
            ST_string_t trimmed = {.data = tok.data + a, .len = e - a};
            if (trimmed.len)
                ST_mod_mark_name(c, trimmed, 1);
        }
        i = j;
    }
}

static void ST_mod_scan_fn(ST_mod_t *c, ST_ir_fn_t *fn) {
    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in; in = in->next) {
            if (in->removed)
                continue;
            switch (in->kind) {
                case ST_IR_CALL: {
                    ST_ir_fn_t *callee = in->call.callee;
                    if (!callee)
                        callee = ST_ir_module_find_fn(c->m, in->call.callee_name);
                    ST_mod_mark_fn(c, callee);
                } break;
                case ST_IR_GLOBAL_ADDR:
                    ST_mod_mark_name(c, in->global_name, 0);
                    break;
                case ST_IR_INLINE_ASM:
                    ST_mod_scan_asm(c, in->inline_asm.tmpl);
                    break;
                case ST_IR_CONST_STRING:
                    if (in->str_index < c->m->strs.count)
                        c->str_used[in->str_index] = 1;
                    break;
                case ST_IR_CONST_TINFO:
                    if (in->str_index < c->m->tinfos.count)
                        c->tinfo_used[in->str_index] = 1;
                    break;
                default:
                    break;
            }
        }
    }
}

static void ST_mod_rebuild_indexes(ST_ir_module_t *m) {
    ST_ht_init(m->arena, &m->fn_index, 64);
    ST_forrange(0, m->fns.count) {
        ST_ir_fn_t *fn = m->fns.items[i];
        ST_ht_generic_t *hk = ST_arena_push(m->arena, sizeof(*hk));
        hk->tag = fn->name.data;
        hk->size = fn->name.len;
        ST_ht_set(&m->fn_index, hk, (ST_ht_generic_t){.tag = fn, .size = 0});
    }
    ST_ht_init(m->arena, &m->global_index, 32);
    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        ST_ht_generic_t *hk = ST_arena_push(m->arena, sizeof(*hk));
        hk->tag = g->name.data;
        hk->size = g->name.len;
        ST_ht_set(&m->global_index, hk,
                  (ST_ht_generic_t){.tag = (void *)(uintptr_t)(i + 1), .size = 0});
    }
}

static void ST_mod_compact_data(ST_mod_t *c) {
    ST_ir_module_t *m = c->m;
    u32 ns = m->strs.count, nt = m->tinfos.count;

    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        for (u32 k = 0; k < g->field_inits.count; k++) {
            ST_ir_global_field_init_t *fi = &g->field_inits.items[k];
            if (fi->is_str_ref && fi->str_index < ns)
                c->str_used[fi->str_index] = 1;
        }
    }

    b8 grew = 1;
    while (grew) {
        grew = 0;
        for (u32 t = 0; t < nt; t++) {
            if (!c->tinfo_used[t])
                continue;
            ST_ir_tinfo_t *ti = &m->tinfos.items[t];
            if (ti->elem_idx >= 0 && !c->tinfo_used[ti->elem_idx]) {
                c->tinfo_used[ti->elem_idx] = 1;
                grew = 1;
            }
            for (u32 k = 0; k < ti->members.count; k++) {
                i32 mi = ti->members.items[k].info_idx;
                if (mi >= 0 && !c->tinfo_used[mi]) {
                    c->tinfo_used[mi] = 1;
                    grew = 1;
                }
            }
        }
    }
    for (u32 t = 0; t < nt; t++) {
        if (!c->tinfo_used[t])
            continue;
        ST_ir_tinfo_t *ti = &m->tinfos.items[t];
        if (ti->name_idx < ns)
            c->str_used[ti->name_idx] = 1;
        for (u32 k = 0; k < ti->members.count; k++)
            if (ti->members.items[k].name_idx < ns)
                c->str_used[ti->members.items[k].name_idx] = 1;
    }

    u32 *smap = ST_zalloc(c->arena, sizeof(u32) * (u64)(ns + 1));
    u32 *tmap = ST_zalloc(c->arena, sizeof(u32) * (u64)(nt + 1));
    u32 w = 0;
    for (u32 i = 0; i < ns; i++) {
        if (c->str_used[i]) {
            smap[i] = w;
            m->strs.items[w++] = m->strs.items[i];
        } else
            c->st->strs_removed++;
    }
    m->strs.count = w;
    w = 0;
    for (u32 i = 0; i < nt; i++) {
        if (c->tinfo_used[i]) {
            tmap[i] = w;
            m->tinfos.items[w++] = m->tinfos.items[i];
        } else
            c->st->tinfos_removed++;
    }
    m->tinfos.count = w;

    for (u32 t = 0; t < m->tinfos.count; t++) {
        ST_ir_tinfo_t *ti = &m->tinfos.items[t];
        ti->name_idx = smap[ti->name_idx];
        if (ti->elem_idx >= 0)
            ti->elem_idx = (i32)tmap[ti->elem_idx];
        for (u32 k = 0; k < ti->members.count; k++) {
            ST_ir_member_t *mb = &ti->members.items[k];
            mb->name_idx = smap[mb->name_idx];
            if (mb->info_idx >= 0)
                mb->info_idx = (i32)tmap[mb->info_idx];
        }
    }
    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        for (u32 k = 0; k < g->field_inits.count; k++) {
            ST_ir_global_field_init_t *fi = &g->field_inits.items[k];
            if (fi->is_str_ref)
                fi->str_index = smap[fi->str_index];
        }
    }
    ST_forrange(0, m->fns.count) {
        ST_ir_fn_t *fn = m->fns.items[i];
        for (u32 bi = 0; bi < fn->blocks.count; bi++) {
            for (ST_ir_inst_t *in = fn->blocks.items[bi]->first; in; in = in->next) {
                if (in->removed)
                    continue;
                if (in->kind == ST_IR_CONST_STRING)
                    in->str_index = smap[in->str_index];
                else if (in->kind == ST_IR_CONST_TINFO)
                    in->str_index = tmap[in->str_index];
            }
        }
    }
}

static void ST_opt_module_dce(ST_arena_t *arena, ST_ir_module_t *m, ST_opt_t *o, b8 final_pass,
                              b8 *g_escaped) {
    ST_opt_stats_t *st = &o->stats;
    ST_ir_fn_t *main_fn = ST_ir_module_find_fn(m, ST_cstr_to_str("main"));
    if (!main_fn || main_fn->is_extern)
        return;

    ST_mod_t c = {.arena = arena, .m = m, .st = st, .g_escaped = g_escaped};
    c.str_used = ST_zalloc(arena, m->strs.count + 1);
    c.tinfo_used = ST_zalloc(arena, m->tinfos.count + 1);

    ST_forrange(0, m->fns.count) m->fns.items[i]->opt_live = 0;
    ST_forrange(0, m->globals.count) m->globals.items[i].opt_live = 0;

    ST_mod_mark_fn(&c, main_fn);
    if (o->keep_root_pub) {
        ST_forrange(0, m->fns.count) {
            ST_ir_fn_t *fn = m->fns.items[i];
            if (!fn->is_extern && fn->is_pub && ST_string_eq(fn->file, m->name))
                ST_mod_mark_fn(&c, fn);
        }
        ST_forrange(0, m->globals.count) {
            ST_ir_global_var_t *g = &m->globals.items[i];

            if (!g->is_extern && g->is_pub && !ST_name_is_mangled(g->name))
                ST_mod_mark_global(&c, g);
        }
    }

    while (c.nwork || c.ngwork) {
        while (c.nwork) {
            ST_ir_fn_t *fn = c.work[--c.nwork];
            if (!fn->is_extern)
                ST_mod_scan_fn(&c, fn);
        }
        while (c.ngwork) {
            ST_ir_global_var_t *g = c.gwork[--c.ngwork];
            for (u32 k = 0; k < g->field_inits.count; k++) {
                ST_ir_global_field_init_t *fi = &g->field_inits.items[k];
                if (fi->is_fn_ref)
                    ST_mod_mark_name(&c, fi->fn_name, 1);
                else if (fi->is_str_ref && fi->str_index < m->strs.count)
                    c.str_used[fi->str_index] = 1;
            }
        }
    }

    u32 w = 0;
    ST_forrange(0, m->fns.count) {
        ST_ir_fn_t *fn = m->fns.items[i];
        if (fn->opt_live) {
            m->fns.items[w++] = fn;
            continue;
        }
        if (fn->is_extern)
            st->externs_removed++;
        else
            st->fns_removed++;
    }
    m->fns.count = w;

    w = 0;
    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        if (g->opt_live) {
            if (g_escaped)
                g_escaped[w] = g_escaped[i];
            m->globals.items[w++] = *g;
        } else
            st->globals_removed++;
    }
    m->globals.count = w;
    ST_mod_rebuild_indexes(m);

    if (final_pass)
        ST_mod_compact_data(&c);

}

static void ST_opt_renumber(ST_ir_fn_t *fn) {
    u32 id = 0;
    ST_forrange(0, fn->blocks.count) {
        for (ST_ir_inst_t *in = fn->blocks.items[i]->first; in; in = in->next)
            if (!in->removed)
                in->id = id++;
    }
    fn->next_value_id = id;
}

static void ST_opt_fn(ST_arena_t *tmp, ST_ir_module_t *m, ST_ir_fn_t *fn, ST_opt_t *o,
                      b8 *g_escaped) {
    ST_opt_stats_t *st = &o->stats;
    for (u32 round = 0; round < 12; round++) {
        b8 changed = 0;
        st->rounds++;
        ST_opt_canonicalize(fn);
        if (o->fn_dce) {
            changed |= ST_opt_fold_branches(fn, st);
            changed |= ST_opt_remove_unreachable(tmp, fn, st);
            changed |= ST_opt_simplify_phis(fn, st);
            changed |= ST_opt_dce(tmp, fn, m, st);
            ST_arena_reset(tmp);
        }
        if (o->forward_loads || o->dse) {
            ST_alias_t *aa = ST_alias_build_ex(tmp, m, fn, g_escaped, st);
            ST_aa_scan(aa);
            if (o->forward_loads && ST_opt_forward_loads(aa, fn, st)) {
                changed = 1;
                ST_opt_canonicalize(fn);
                ST_arena_reset(tmp);
                aa = ST_alias_build_ex(tmp, m, fn, g_escaped, st);
                ST_aa_scan(aa);
            }
            if (o->dse) {
                changed |= ST_dse_write_only(aa, fn, st);
                changed |= ST_dse_liveness(aa, fn, m, st);
                changed |= ST_dse_block_local(aa, fn, st);
            }
            ST_arena_reset(tmp);
            if (o->fn_dce) {
                changed |= ST_opt_dce(tmp, fn, m, st);
                ST_arena_reset(tmp);
            }
        }
        if (!changed)
            break;
    }
    ST_opt_canonicalize(fn);
    ST_opt_renumber(fn);
}

void ST_opt_default(ST_opt_t *o) {
    memset(o, 0, sizeof(*o));
    o->module_dce = 1;
    o->fn_dce = 1;
    o->dse = 1;
    o->forward_loads = 1;
    o->keep_root_pub = 1;
    o->verify = getenv("STORTHC_OPT_VERIFY") != NULL;
}

static b8 *ST_opt_global_escapes(ST_arena_t *run, ST_arena_t *tmp, ST_ir_module_t *m) {
    b8 *esc = ST_zalloc(run, m->globals.count + 1);
    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        if (g->is_pub || g->is_extern)
            esc[i] = 1;
    }
    ST_mod_t c = {.arena = tmp, .m = m, .g_escaped = esc};
    ST_forrange(0, m->fns.count) {
        ST_ir_fn_t *fn = m->fns.items[i];
        if (fn->is_extern)
            continue;
        ST_alias_t *aa = ST_alias_build_ex(tmp, m, fn, esc, NULL);
        ST_aa_scan(aa);
        ST_forrange(0, fn->blocks.count) {
            for (ST_ir_inst_t *in = fn->blocks.items[i]->first; in; in = in->next)
                if (!in->removed && in->kind == ST_IR_INLINE_ASM)
                    ST_mod_scan_asm(&c, in->inline_asm.tmpl);
        }
        ST_arena_reset(tmp);
        c.work = NULL;
        c.gwork = NULL;
        c.nwork = c.capwork = c.ngwork = c.capgwork = 0;
    }
    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        for (u32 k = 0; k < g->field_inits.count; k++) {
            ST_ir_global_field_init_t *fi = &g->field_inits.items[k];
            if (fi->is_fn_ref) {
                i32 gi = ST_global_index(m, fi->fn_name);
                if (gi >= 0)
                    esc[gi] = 1;
            }
        }
    }

    return esc;
}

b8 ST_opt_run(ST_ir_module_t *m, ST_opt_t *o) {
    memset(&o->stats, 0, sizeof(o->stats));

    ST_ir_fn_t *main_fn = ST_ir_module_find_fn(m, ST_cstr_to_str("main"));
    b8 have_main = main_fn && !main_fn->is_extern;

    ST_arena_t *run = ST_arena_alloc();
    ST_arena_t *tmp = ST_arena_alloc();

    if (o->module_dce && have_main) {
        ST_opt_module_dce(tmp, m, o, 0, NULL);
        ST_arena_reset(tmp);
    }

    b8 *g_escaped = NULL;
    if (o->dse || o->forward_loads)
        g_escaped = ST_opt_global_escapes(run, tmp, m);

    b8 ok = 1;
    ST_forrange(0, m->fns.count) {
        ST_ir_fn_t *fn = m->fns.items[i];
        if (fn->is_extern || !fn->blocks.count)
            continue;
        ST_opt_fn(tmp, m, fn, o, g_escaped);
        if (o->verify && !ST_opt_verify_fn(tmp, fn))
            ok = 0;
        ST_arena_reset(tmp);
    }

    if (o->module_dce && have_main)
        ST_opt_module_dce(tmp, m, o, 1, g_escaped);
    ST_arena_free(tmp);
    ST_arena_free(run);
    return ok;
}

void ST_opt_print_stats(FILE *out, ST_opt_t *o) {
    ST_opt_stats_t *s = &o->stats;
    fprintf(out, "optimizer (%u rounds)\n", s->rounds);
    fprintf(out, "  module     : %u functions, %u extern declarations, %u globals, %u strings, "
                 "%u type records removed\n",
            s->fns_removed, s->externs_removed, s->globals_removed, s->strs_removed,
            s->tinfos_removed);
    fprintf(out, "  dead code  : %u instructions, %u blocks, %u branches folded, %u phis simplified\n",
            s->insts_removed, s->blocks_removed, s->branches_folded, s->phis_simplified);
    fprintf(out, "  dead stores: %u never read, %u not live, %u overwritten, %u memsets\n",
            s->stores_dead_alloca, s->stores_dead_live, s->stores_overwritten, s->memsets_removed);
    fprintf(out, "  loads      : %u forwarded\n", s->loads_forwarded);
    fprintf(out, "  alias      : %u queries (%u no, %u may, %u partial, %u must)\n", s->alias_queries,
            s->alias_no, s->alias_may, s->alias_partial, s->alias_must);
}
