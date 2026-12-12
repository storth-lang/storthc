#include "st_nasm.h"
#include "st_dwarf.h"
#include "../middle/st_abi.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *arg_regs[] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
#define ST_N_ARG_REGS ((u32)ST_array_len(arg_regs))
static const char *xmm_regs[] = {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"};
#define ST_N_XMM_REGS ((u32)ST_array_len(xmm_regs))

static const char *ST_asm_reserved_words[] = {
    "al", "ah", "bl", "bh", "cl", "ch", "dl", "dh", "spl", "bpl", "sil", "dil",
    "ax", "bx", "cx", "dx", "sp", "bp", "si", "di",
    "eax", "ebx", "ecx", "edx", "esp", "ebp", "esi", "edi",
    "rax", "rbx", "rcx", "rdx", "rsp", "rbp", "rsi", "rdi",
    "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
    "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b",
    "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w",
    "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d",
    "cs", "ds", "es", "fs", "gs", "ss",
    NULL,
};

static b8 ST_asm_name_reserved(ST_string_t name) {
    for (u32 i = 0; ST_asm_reserved_words[i]; i++) {
        const char *r = ST_asm_reserved_words[i];
        u32 rlen = (u32)strlen(r);
        if (name.len != rlen)
            continue;
        b8 match = 1;
        for (u32 k = 0; k < rlen; k++) {
            char c = (char)name.data[k];
            if (c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            if (c != r[k]) {
                match = 0;
                break;
            }
        }
        if (match)
            return 1;
    }
    return 0;
}

static b8 ST_rename_main;

static ST_string_t ST_sym_name(ST_string_t name) {
    if (ST_rename_main && ST_string_eq_cstr(name, "main"))
        return ST_cstr_to_str("storth_main");
    return name;
}

static void ST_emit_sym(FILE *out, ST_string_t name) {
    name = ST_sym_name(name);
    if (ST_asm_name_reserved(name))
        fputc('_', out);
    fprintf(out, ST_sv_fmt, ST_sv_args(name));
}

typedef struct {
    ST_ir_fn_t *fn;
    u32 hidden_ret_off;
    u32 next_int_arg, next_float_arg, next_stack_arg;
} ST_gen_ctx_t;

static i32 ST_slot(ST_ir_inst_t *v) {
    while (v->repl)
        v = v->repl;
    return -8 * (i32)(v->id + 1);
}

static void ST_int_narrow(FILE *out, ST_ty_t *ty) {
    u32 size = ty && ty->size ? ty->size : 8;
    b8 _signed = ty && (ty->kind == ST_TY_INT || ty->kind == ST_TY_ENUM) && ty->is_signed;
    switch (size) {
        case 1:
            fprintf(out, "%s rax, al\n", _signed ? "movsx" : "movzx");
            break;
        case 2:
            fprintf(out, "%s rax, ax\n", _signed ? "movsx" : "movzx");
            break;
        case 4:
            if (_signed)
                fprintf(out, "movsxd rax, eax\n");
            else
                fprintf(out, "mov eax, eax\n");
            break;
        default:
            break;
    }
}

static void ST_load(FILE *out, const char *reg, ST_ir_inst_t *v) {
    fprintf(out, "    mov %s, [rbp%+d]\n", reg, ST_slot(v));
}

static void ST_fload(FILE *out, const char *reg, ST_ir_inst_t *v) {
    fprintf(out, "    movsd %s, [rbp%+d]\n", reg, ST_slot(v));
}

static u32 ST_call_ret_count(ST_ir_inst_t *call_inst) {
    if (call_inst->kind == ST_IR_CALL_INDIRECT) {
        if (!call_inst->call_ind.fn_ty)
            return 1;
        u32 total_eb = ST_abi_ret_slots(&call_inst->call_ind.fn_ty->rets);
        return total_eb ? total_eb : 1;
    }
    if (!call_inst->call.callee || !call_inst->call.callee->ty)
        return 1;
    u32 total_eb = ST_abi_ret_slots(&call_inst->call.callee->ty->rets);
    return total_eb ? total_eb : 1;
}

static b8 ST_call_ret0_is_float(ST_ir_inst_t *call_inst) {
    ST_ty_t *fty = call_inst->kind == ST_IR_CALL_INDIRECT
                       ? call_inst->call_ind.fn_ty
                       : (call_inst->call.callee ? call_inst->call.callee->ty : NULL);
    if (fty && fty->kind == ST_TY_FN && fty->rets.count > 0 && fty->rets.items[0])
        return ST_ty_is_float(fty->rets.items[0]);
    return call_inst->ty && ST_ty_is_float(call_inst->ty);
}

static i32 ST_ret_buf_off(ST_ir_inst_t *call_inst, u32 index) {
    u32 off = call_inst->kind == ST_IR_CALL_INDIRECT ? call_inst->call_ind.ret_buf_offset
                                                      : call_inst->call.ret_buf_offset;
    return (i32)(8 * index) - (i32)off;
}

static void ST_mem_load(FILE *out, ST_ty_t *ty) {
    u32 size = ty && ty->size ? ty->size : 8;
    b8 _signed = ty && (ty->kind == ST_TY_INT || ty->kind == ST_TY_ENUM) && ty->is_signed;
    switch (size) {
        case 1:
            fprintf(out, "    %s rax, byte [rcx]\n", _signed ? "movsx" : "movzx");
            break;
        case 2:
            fprintf(out, "    %s rax, word [rcx]\n", _signed ? "movsx" : "movzx");
            break;
        case 4: {
            if (_signed) {
                fprintf(out, "    movsxd rax, dword [rcx]\n");
                break;
            } else {
                fprintf(out, "    mov eax, dword [rcx]\n");
                break;
            }
            break;
        }
        default:
            fprintf(out, "    mov rax, [rcx]\n");
            break;
    }
}

static void ST_mem_store(FILE *out, ST_ty_t *ty) {
    u32 size = ty && ty->size ? ty->size : 8;
    switch (size) {
        case 1:
            fprintf(out, "    mov [rcx], al\n");
            break;
        case 2:
            fprintf(out, "    mov [rcx], ax\n");
            break;
        case 4:
            fprintf(out, "    mov [rcx], eax\n");
            break;
        default:
            fprintf(out, "    mov [rcx], rax\n");
            break;
    }
}

static void ST_gen_scalar_data(FILE *out, u32 size, b8 is_float, i64 iv, f64 fv) {
    if (is_float) {
        if (size == 4) {
            u32 bits;
            float f = (float)fv;
            memcpy(&bits, &f, sizeof(bits));
            fprintf(out, "    dd 0x%08x\n", bits);
        } else {
            u64 bits;
            memcpy(&bits, &fv, sizeof(bits));
            fprintf(out, "    dq 0x%016llx\n", (unsigned long long)bits);
        }
        return;
    }
    switch (size) {
        case 1:
            fprintf(out, "    db %lld\n", (long long)iv);
            break;
        case 2:
            fprintf(out, "    dw %lld\n", (long long)iv);
            break;
        case 4:
            fprintf(out, "    dd %lld\n", (long long)iv);
            break;
        default:
            fprintf(out, "    dq %lld\n", (long long)iv);
            break;
    }
}

static int ST_global_field_init_cmp(const void *a, const void *b) {
    const ST_ir_global_field_init_t *x = a;
    const ST_ir_global_field_init_t *y = b;
    if (x->offset != y->offset)
        return x->offset < y->offset ? -1 : 1;
    return 0;
}

static void ST_gen_struct_global_data(FILE *out, ST_arena_t *arena, ST_ir_global_var_t *g) {
    u32 n = g->field_inits.count;
    ST_ir_global_field_init_t *sorted = ST_arena_push(arena, sizeof(*sorted) * (n ? n : 1));
    ST_forrange(0, n) sorted[i] = g->field_inits.items[i];
    qsort(sorted, n, sizeof(*sorted), ST_global_field_init_cmp);
    u32 cursor = 0;
    ST_forrange(0, n) {
        ST_ir_global_field_init_t *fi = &sorted[i];
        if (fi->offset > cursor)
            fprintf(out, "    times %u db 0\n", fi->offset - cursor);
        if (fi->is_fn_ref) {
            fprintf(out, "    dq ");
            ST_emit_sym(out, fi->fn_name);
            fprintf(out, "\n");
        } else if (fi->is_str_ref)
            fprintf(out, "    dq str_%u_data\n", fi->str_index);
        else
            ST_gen_scalar_data(out, fi->size, fi->is_float, fi->i, fi->f);
        cursor = fi->offset + fi->size;
    }
    u32 total = g->ty && g->ty->size ? g->ty->size : cursor;
    if (total > cursor)
        fprintf(out, "    times %u db 0\n", total - cursor);
}

// @note: module globals are mangled as 'Module__name'; the debugger should see 'name'.
static ST_string_t ST_dbg_global_display_name(ST_string_t n) {
    for (u32 i = n.len; i >= 3; i--)
        if (n.data[i - 1] == '_' && n.data[i - 2] == '_' && i - 2 > 0 && i < n.len)
            return (ST_string_t){.data = n.data + i, .len = n.len - i};
    return n;
}

static void ST_dbg_register_global(ST_ir_module_t *m, ST_ir_global_var_t *g, ST_dbg_info_t *dbg) {
    if (!dbg || g->is_extern || !g->ty)
        return;
    ST_string_t label = g->name;
    if (ST_asm_name_reserved(g->name)) {
        u8 *b = ST_arena_push(m->arena, g->name.len + 1);
        b[0] = '_';
        memcpy(b + 1, g->name.data, g->name.len);
        label = (ST_string_t){.data = b, .len = g->name.len + 1};
    }
    ST_dbg_add_global(m->arena, dbg, ST_dbg_global_display_name(g->name), label, g->ty);
}

static void ST_generate_globals(FILE *out, ST_ir_module_t *m, ST_dbg_info_t *dbg) {
    ST_forrange(0, m->globals.count) ST_dbg_register_global(m, &m->globals.items[i], dbg);
    if (!m->globals.count)
        return;
    ST_forrange(0, m->globals.count) {
        ST_ir_global_var_t *g = &m->globals.items[i];
        if (g->is_extern) {
            fprintf(out, "extern "); ST_emit_sym(out, g->name); fprintf(out, "\n");
        }
    }
    b8 any_init = 0, any_uninit = 0;
    ST_forrange(0, m->globals.count) {
        if (m->globals.items[i].is_extern)
            continue;
        if (m->globals.items[i].has_init || m->globals.items[i].field_inits.count)
            any_init = 1;
        else
            any_uninit = 1;
    }
    if (any_init) {
        fprintf(out, "\nsection .data\n");
        ST_forrange(0, m->globals.count) {
            ST_ir_global_var_t *g = &m->globals.items[i];
            if (g->is_extern)
                continue;
            if (!g->has_init && !g->field_inits.count)
                continue;
            u32 align = g->ty && g->ty->align ? g->ty->align : 8;
            if (g->is_pub) {
                fprintf(out, "global "); ST_emit_sym(out, g->name); fprintf(out, "\n");
            }
            fprintf(out, "align %u\n", align);
            ST_emit_sym(out, g->name); fprintf(out, ":\n");
            if (g->field_inits.count) {
                ST_gen_struct_global_data(out, m->arena, g);
                continue;
            }
            u32 size = g->ty && g->ty->size ? g->ty->size : 8;
            ST_gen_scalar_data(out, size, g->init_is_float, g->init_int, g->init_float);
        }
    }
    if (any_uninit) {
        fprintf(out, "\nsection .bss\n");
        ST_forrange(0, m->globals.count) {
            ST_ir_global_var_t *g = &m->globals.items[i];
            if (g->is_extern)
                continue;
            if (g->has_init || g->field_inits.count)
                continue;
            u32 size = g->ty && g->ty->size ? g->ty->size : 8;
            u32 align = g->ty && g->ty->align ? g->ty->align : 8;
            if (g->is_pub) {
                fprintf(out, "global "); ST_emit_sym(out, g->name); fprintf(out, "\n");
            }
            fprintf(out, "align %u\n", align);
            ST_emit_sym(out, g->name); fprintf(out, ":\n");
            fprintf(out, "    resb %u\n", size);
        }
    }
}

static void ST_generate_tinfos(FILE *out, ST_ir_module_t *m) {
    if (!m->tinfos.count)
        return;
    fprintf(out, "\nsection .rodata\n");
    ST_forrange(0, m->tinfos.count) ST_ir_emit_tinfo(out, m, (u32)i);
}

static void ST_generate_strs(FILE *out, ST_ir_module_t *m) {
    if (!m->strs.count)
        return;
    fprintf(out, "\nsection .rodata\n");
    ST_forrange(0, m->strs.count) {
        ST_string_t s = m->strs.items[i];
        fprintf(out, "str_%u_data: db ", (u32)i);
        for (u32 j = 0; j < s.len; j++) {
            fprintf(out, "0x%02x, ", (u8)s.data[j]);
        }
        fprintf(out, "0\n");
        fprintf(out, "align 8\n");
        fprintf(out, "str_%u:\n", (u32)i);
        fprintf(out, "    dq str_%u_data\n", (u32)i);
        fprintf(out, "    dq %u\n", (u32)s.len);
    }
}

static void ST_emit_mem_arg_copy(FILE *out, ST_ir_inst_t *arg, u32 dest_off) {
    u32 size = arg->mem_arg.agg_ty && arg->mem_arg.agg_ty->size ? arg->mem_arg.agg_ty->size : 8;
    ST_load(out, "rcx", arg->mem_arg.addr);
    u32 off = 0;
    while (size - off >= 8) {
        fprintf(out, "    mov rax, [rcx+%u]\n", off);
        fprintf(out, "    mov [rsp+%u], rax\n", dest_off + off);
        off += 8;
    }
    if (size - off >= 4) {
        fprintf(out, "    mov eax, [rcx+%u]\n", off);
        fprintf(out, "    mov [rsp+%u], eax\n", dest_off + off);
        off += 4;
    }
    if (size - off >= 2) {
        fprintf(out, "    movzx eax, word [rcx+%u]\n", off);
        fprintf(out, "    mov [rsp+%u], ax\n", dest_off + off);
        off += 2;
    }
    if (size - off >= 1) {
        fprintf(out, "    movzx eax, byte [rcx+%u]\n", off);
        fprintf(out, "    mov [rsp+%u], al\n", dest_off + off);
        off += 1;
    }
}

static u32 ST_emit_call_args(FILE *out, ST_ir_insts_t *args, u32 reserved_int_regs,
                             u32 *out_stack_bytes) {
    u32 int_idx = reserved_int_regs, float_idx = 0, n_stack_slots = 0;
    b8 stack_arg[256];
    u32 slots[256];
    u32 n = args->count < 256 ? args->count : 256;
    ST_forrange(0, n) {
        ST_ir_inst_t *arg = args->items[i];
        if (arg->kind == ST_IR_MEM_ARG) {
            u32 size =
                arg->mem_arg.agg_ty && arg->mem_arg.agg_ty->size ? arg->mem_arg.agg_ty->size : 8;
            slots[i] = (size + 7u) / 8u;
            stack_arg[i] = 1;
            n_stack_slots += slots[i];
            continue;
        }
        slots[i] = 1;
        b8 is_f = arg->ty && ST_ty_is_float(arg->ty);
        if (is_f) {
            stack_arg[i] = float_idx >= ST_N_XMM_REGS;
            if (!stack_arg[i])
                float_idx++;
        } else {
            stack_arg[i] = int_idx >= ST_N_ARG_REGS;
            if (!stack_arg[i])
                int_idx++;
        }
        if (stack_arg[i])
            n_stack_slots++;
    }

    u32 stack_bytes = ((n_stack_slots * 8) + 15) & ~15u;
    if (out_stack_bytes)
        *out_stack_bytes = stack_bytes;
    if (stack_bytes)
        fprintf(out, "    sub rsp, %u\n", stack_bytes);

    u32 k = 0;
    ST_forrange(0, n) {
        if (!stack_arg[i])
            continue;
        ST_ir_inst_t *arg = args->items[i];
        if (arg->kind == ST_IR_MEM_ARG) {
            ST_emit_mem_arg_copy(out, arg, 8u * k);
            k += slots[i];
            continue;
        }
        if (arg->ty && ST_ty_is_float(arg->ty)) {
            ST_fload(out, "xmm0", arg);
            if (arg->ty->size == 4)
                fprintf(out, "    cvtsd2ss xmm0, xmm0\n");
            fprintf(out, "    movsd [rsp+%u], xmm0\n", 8u * k);
        } else {
            ST_load(out, "rax", arg);
            fprintf(out, "    mov [rsp+%u], rax\n", 8u * k);
        }
        k++;
    }

    int_idx = reserved_int_regs;
    float_idx = 0;
    ST_forrange(0, n) {
        if (stack_arg[i])
            continue;
        ST_ir_inst_t *arg = args->items[i];
        if (arg->ty && ST_ty_is_float(arg->ty)) {
            ST_fload(out, xmm_regs[float_idx], arg);
            if (arg->ty->size == 4)
                fprintf(out, "    cvtsd2ss %s, %s\n", xmm_regs[float_idx], xmm_regs[float_idx]);
            float_idx++;
        } else {
            ST_load(out, arg_regs[int_idx], arg);
            int_idx++;
        }
    }

    return float_idx;
}

static void ST_truncate_int(FILE *out, ST_ty_t *ty) {
    if (!ty || ty->kind != ST_TY_INT || ty->width >= 64)
        return;
    if (ty->width == 32) {
        fprintf(out, ty->is_signed ? "    movsxd rax, eax\n" : "    mov eax, eax\n");
    } else if (ty->width == 16) {
        fprintf(out, ty->is_signed ? "    movsx rax, ax\n" : "    movzx rax, ax\n");
    } else if (ty->width == 8) {
        fprintf(out, ty->is_signed ? "    movsx rax, al\n" : "    movzx rax, al\n");
    }
}

static void ST_icmp(FILE *out, ST_ir_inst_t *in, const char *setcc) {
    ST_load(out, "rax", in->bin.l);
    ST_load(out, "rcx", in->bin.r);
    fprintf(out, "    cmp rax, rcx\n");
    fprintf(out, "    %s al\n", setcc);
    fprintf(out, "    movzx rax, al\n");
}

static void ST_fcmp(FILE *out, ST_ir_inst_t *in, ST_ir_op_t kind) {
    ST_fload(out, "xmm0", in->bin.l);
    ST_fload(out, "xmm1", in->bin.r);
    fprintf(out, "    ucomisd xmm0, xmm1\n");
    switch (kind) {
        case ST_IR_FCMP_EQ:
            fprintf(out, "    sete al\n    setnp cl\n    and al, cl\n    movzx rax, al\n");
            break;
        case ST_IR_FCMP_NE:
            fprintf(out, "    setne al\n    setp cl\n    or al, cl\n    movzx rax, al\n");
            break;
        case ST_IR_FCMP_LT:
            fprintf(out, "    setb al\n    setnp cl\n    and al, cl\n    movzx rax, al\n");
            break;
        case ST_IR_FCMP_LE:
            fprintf(out, "    setbe al\n    setnp cl\n    and al, cl\n    movzx rax, al\n");
            break;
        case ST_IR_FCMP_GT:
            fprintf(out, "    seta al\n    movzx rax, al\n");
            break;
        case ST_IR_FCMP_GE:
            fprintf(out, "    setae al\n    movzx rax, al\n");
            break;
        default:
            break;
    }
}

static void ST_generate_inst(FILE *out, ST_gen_ctx_t *ctx, ST_ir_inst_t *in) {
    _Static_assert(ST_IR_COUNT == 54, "IR count exceeded");
    if (in->removed)
        return;
    switch (in->kind) {
        case ST_IR_CONST_INT: {
            fprintf(out, "    mov rax, %ld\n", in->const_int);
        } break;
        case ST_IR_CONST_FLOAT: {
            u64 bits;
            memcpy(&bits, &in->const_float, sizeof(bits));
            fprintf(out, "    mov rax, 0x%016llx\n", (unsigned long long)bits);
            fprintf(out, "    movq xmm0, rax\n");
        } break;
        case ST_IR_CONST_STRING: {
            fprintf(out, "    lea rax, [rel str_%u]\n", in->str_index);
        } break;
        case ST_IR_CONST_TINFO: {
            fprintf(out, "    lea rax, [rel tinfo_%u]\n", in->str_index);
        } break;
        case ST_IR_ADD: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    add rax, rcx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_SUB: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    sub rax, rcx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_MUL: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    imul rax, rcx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_SDIV: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    cqo\n");
            fprintf(out, "    idiv rcx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_EXTRACT_OP: {
            ST_ir_inst_t *agg = in->extract.agg;
            u32 rc = (agg->kind == ST_IR_CALL || agg->kind == ST_IR_CALL_INDIRECT)
                         ? ST_call_ret_count(agg)
                         : 0;
            b8 want_float = in->ty && ST_ty_is_float(in->ty);
            if (rc >= 2) {
                if (want_float)
                    fprintf(out, "    movsd xmm0, [rbp%+d]\n", ST_ret_buf_off(agg, in->extract.index));
                else
                    fprintf(out, "    mov rax, [rbp%+d]\n", ST_ret_buf_off(agg, in->extract.index));
            } else if (in->extract.index == 0) {
                if (want_float)
                    ST_fload(out, "xmm0", agg);
                else
                    ST_load(out, "rax", agg);
            } else
                ST_todo("extract index >0 from a non multi-return value");
        } break;
        case ST_IR_UDIV: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    xor edx, edx\n");
            fprintf(out, "    div rcx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_SREM: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    cqo\n");
            fprintf(out, "    idiv rcx\n");
            fprintf(out, "    mov rax, rdx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_UREM: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    xor edx, edx\n");
            fprintf(out, "    div rcx\n");
            fprintf(out, "    mov rax, rdx\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_FADD: {
            ST_fload(out, "xmm0", in->bin.l);
            ST_fload(out, "xmm1", in->bin.r);
            fprintf(out, "    addsd xmm0, xmm1\n");
        } break;
        case ST_IR_FSUB: {
            ST_fload(out, "xmm0", in->bin.l);
            ST_fload(out, "xmm1", in->bin.r);
            fprintf(out, "    subsd xmm0, xmm1\n");
        } break;
        case ST_IR_FMUL: {
            ST_fload(out, "xmm0", in->bin.l);
            ST_fload(out, "xmm1", in->bin.r);
            fprintf(out, "    mulsd xmm0, xmm1\n");
        } break;
        // Todo check div by 0.
        case ST_IR_FDIV: {
            ST_fload(out, "xmm0", in->bin.l);
            ST_fload(out, "xmm1", in->bin.r);
            fprintf(out, "    divsd xmm0, xmm1\n");
        } break;
        case ST_IR_NEG: {
            ST_load(out, "rax", in->unary.v);
            fprintf(out, "    neg rax\n");
            ST_truncate_int(out, in->ty);
        } break;
        case ST_IR_FNEG: {
            ST_fload(out, "xmm0", in->unary.v);
            fprintf(out, "    mov rax, 0x8000000000000000\n");
            fprintf(out, "    movq xmm1, rax\n");
            fprintf(out, "    xorpd xmm0, xmm1\n");
        } break;
        case ST_IR_AND: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    and rax, rcx\n");
        } break;
        case ST_IR_OR: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    or rax, rcx\n");
        } break;
        case ST_IR_XOR: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    xor rax, rcx\n");
        } break;
        case ST_IR_SHL: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    shl rax, cl\n");
        } break;
        case ST_IR_LSHR: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    shr rax, cl\n");
        } break;
        case ST_IR_ASHR: {
            ST_load(out, "rax", in->bin.l);
            ST_load(out, "rcx", in->bin.r);
            fprintf(out, "    sar rax, cl\n");
        } break;
        case ST_IR_NOT: {
            ST_load(out, "rax", in->unary.v);
            fprintf(out, "    not rax\n");
        } break;
        case ST_IR_ICMP_EQ:
            ST_icmp(out, in, "sete");
            break;
        case ST_IR_ICMP_NE:
            ST_icmp(out, in, "setne");
            break;
        case ST_IR_ICMP_SLT:
            ST_icmp(out, in, "setl");
            break;
        case ST_IR_ICMP_SLE:
            ST_icmp(out, in, "setle");
            break;
        case ST_IR_ICMP_SGT:
            ST_icmp(out, in, "setg");
            break;
        case ST_IR_ICMP_SGE:
            ST_icmp(out, in, "setge");
            break;
        case ST_IR_ICMP_ULT:
            ST_icmp(out, in, "setb");
            break;
        case ST_IR_ICMP_ULE:
            ST_icmp(out, in, "setbe");
            break;
        case ST_IR_ICMP_UGT:
            ST_icmp(out, in, "seta");
            break;
        case ST_IR_ICMP_UGE:
            ST_icmp(out, in, "setae");
            break;
        case ST_IR_FCMP_EQ:
            ST_fcmp(out, in, ST_IR_FCMP_EQ);
            break;
        case ST_IR_FCMP_NE:
            ST_fcmp(out, in, ST_IR_FCMP_NE);
            break;
        case ST_IR_FCMP_LT:
            ST_fcmp(out, in, ST_IR_FCMP_LT);
            break;
        case ST_IR_FCMP_LE:
            ST_fcmp(out, in, ST_IR_FCMP_LE);
            break;
        case ST_IR_FCMP_GT:
            ST_fcmp(out, in, ST_IR_FCMP_GT);
            break;
        case ST_IR_FCMP_GE:
            ST_fcmp(out, in, ST_IR_FCMP_GE);
            break;
        case ST_IR_CAST: {
            ST_ir_inst_t *src = in->cast.v;
            ST_ty_t *sty = src->ty;
            ST_ty_t *dty = in->ty;
            b8 sf = sty && ST_ty_is_float(sty);
            b8 df = dty && ST_ty_is_float(dty);
            if (sf && df) {
                ST_fload(out, "xmm0", src);
                if (dty->size == 4) {
                    fprintf(out, "cvtsd2ss xmm0, xmm0\n");
                    fprintf(out, "cvtss2sd xmm0, xmm0\n");
                }
            } else if (sf && !df) {
                ST_fload(out, "xmm0", src);
                fprintf(out, "cvttsd2si rax, xmm0\n");
                ST_int_narrow(out, dty);
            } else if (!sf && df) {
                ST_load(out, "rax", src);
                if (sty && !sty->is_signed && sty->size == 8) {
                    fprintf(out, "test rax, rax\n");
                    fprintf(out, "js .u64f_%u\n", in->id);
                    fprintf(out, "cvtsi2sd xmm0, rax\n");
                    fprintf(out, "jmp .u64f_%u_done\n", in->id);
                    fprintf(out, ".u64f_%u:\n", in->id);
                    fprintf(out, "mov rcx, rax\n");
                    fprintf(out, "shr rcx, 1\n");
                    fprintf(out, "and rax, 1\n");
                    fprintf(out, "or rcx, rax\n");
                    fprintf(out, "cvtsi2sd xmm0, rcx\n");
                    fprintf(out, "addsd xmm0, xmm0\n");
                    fprintf(out, ".u64f_%u_done:\n", in->id);
                } else {
                    if (sty && !sty->is_signed && sty->size && sty->size < 8)
                        fprintf(out, "mov eax, eax\n");
                    fprintf(out, "cvtsi2sd xmm0, rax\n");
                }
                if (dty->size == 4) {
                    fprintf(out, "cvtsd2ss xmm0, xmm0\n");
                    fprintf(out, "cvtss2sd xmm0, xmm0\n");
                }
            } else {
                ST_load(out, "rax", src);
                ST_int_narrow(out, dty);
            }

        } break;
        case ST_IR_PARAM: {
            if (in->force_stack_arg) {
                fprintf(out, "    mov rax, [rbp+%u]\n", 16u + 8u * ctx->next_stack_arg);
                ctx->next_stack_arg++;
            } else if (in->ty && ST_ty_is_float(in->ty)) {
                b8 narrow = in->ty->size == 4;
                if (ctx->next_float_arg >= ST_N_XMM_REGS) {
                    fprintf(out, "    %s xmm0, [rbp+%u]\n", narrow ? "movss" : "movsd",
                            16u + 8u * ctx->next_stack_arg);
                    ctx->next_stack_arg++;
                } else {
                    fprintf(out, "%s xmm0, %s\n", narrow ? "movss" : "movsd",
                            xmm_regs[ctx->next_float_arg]);
                    ctx->next_float_arg++;
                }

                if (narrow)
                    fprintf(out, "    cvtss2sd xmm0, xmm0\n");
            } else {
                u32 shift = ctx->hidden_ret_off ? 1 : 0;
                u32 idx = ctx->next_int_arg + shift;
                if (idx >= ST_N_ARG_REGS) {
                    fprintf(out, "    mov rax, [rbp+%u]\n", 16u + 8u * ctx->next_stack_arg);
                    ctx->next_stack_arg++;
                } else {
                    fprintf(out, "    mov rax, %s\n", arg_regs[idx]);
                    ctx->next_int_arg++;
                }
            }
        } break;
        case ST_IR_CALL: {
            u32 rc = ST_call_ret_count(in);
            u32 reserved = 0;
            if (ST_abi_ret_is_indirect(rc)) {
                fprintf(out, "    lea rdi, [rbp%+d]\n", ST_ret_buf_off(in, 0));
                reserved = 1;
            }
            u32 stack_bytes = 0;
            u32 float_idx = ST_emit_call_args(out, &in->call.args, reserved, &stack_bytes);

            fprintf(out, "    mov al, %u\n", float_idx);
            fprintf(out, "    call "); ST_emit_sym(out, in->call.callee_name); fprintf(out, "\n");
            if (stack_bytes)
                fprintf(out, "    add rsp, %u\n", stack_bytes);

            if (rc == 2) {
		ST_ty_t *r0 = (in->call.callee && in->call.callee->ty &&
  		               in->call.callee->ty->rets.count > 0)
			       ? in->call.callee->ty->rets.items[0] : NULL;
       		ST_ty_t *r1 = (in->call.callee && in->call.callee->ty &&
  		               in->call.callee->ty->rets.count > 1)
			       ? in->call.callee->ty->rets.items[1] : NULL;

	       if (r0 && ST_ty_is_float(r0)) {
		   if (r0->size == 4)
                       fprintf(out, "    cvtss2sd xmm0, xmm0\n");
                   fprintf(out, "    movsd [rbp%+d], xmm0\n", ST_ret_buf_off(in, 0));
               } else {
		   fprintf(out, "    mov [rbp%+d], rax\n", ST_ret_buf_off(in, 0));
	       }

	       if (r1 && ST_ty_is_float(r1)) {
		   if (r1->size == 4)
                       fprintf(out, "    cvtss2sd xmm1, xmm1\n");
                   fprintf(out, "    movsd [rbp%+d], xmm1\n", ST_ret_buf_off(in, 1));
               } else {
		   fprintf(out, "    mov [rbp%+d], rdx\n", ST_ret_buf_off(in, 1));
	       }

	       if (r0 && ST_ty_is_float(r0))
                   fprintf(out, "    movsd xmm0, [rbp%+d]\n", ST_ret_buf_off(in, 0));
	       else
	           fprintf(out, "    mov rax, [rbp%+d]\n", ST_ret_buf_off(in, 0));
            } else if (ST_abi_ret_is_indirect(rc))
	        if (ST_call_ret0_is_float(in))
                    fprintf(out, "    movsd xmm0, [rbp%+d]\n", ST_ret_buf_off(in, 0));
                else
		    fprintf(out, "    mov rax, [rbp%+d]\n", ST_ret_buf_off(in, 0));
            else if (rc == 1 && in->ty && ST_ty_is_float(in->ty) && in->ty->size == 4)
                fprintf(out, "    cvtss2sd xmm0, xmm0\n");
        } break;
        case ST_IR_CALL_INDIRECT: {
            u32 rc = ST_call_ret_count(in);
            u32 reserved = 0;
            if (ST_abi_ret_is_indirect(rc)) {
                fprintf(out, "    lea rdi, [rbp%+d]\n", ST_ret_buf_off(in, 0));
                reserved = 1;
            }
            u32 stack_bytes = 0;
            u32 float_idx = ST_emit_call_args(out, &in->call_ind.args, reserved, &stack_bytes);
            fprintf(out, "    mov al, %u\n", float_idx);
            ST_load(out, "r10", in->call_ind.callee_ptr);
            fputs("    call r10\n", out);
            if (stack_bytes)
                fprintf(out, "    add rsp, %u\n", stack_bytes);

            if (rc == 2) {
                ST_ty_t *r0 = (in->call_ind.fn_ty && in->call_ind.fn_ty->rets.count > 0)
                                  ? in->call_ind.fn_ty->rets.items[0] : NULL;
                ST_ty_t *r1 = (in->call_ind.fn_ty && in->call_ind.fn_ty->rets.count > 1)
                                  ? in->call_ind.fn_ty->rets.items[1] : NULL;

                if (r0 && ST_ty_is_float(r0)) {
                    if (r0->size == 4)
                        fprintf(out, "    cvtss2sd xmm0, xmm0\n");
                    fprintf(out, "    movsd [rbp%+d], xmm0\n", ST_ret_buf_off(in, 0));
                } else {
                    fprintf(out, "    mov [rbp%+d], rax\n", ST_ret_buf_off(in, 0));
                }

                if (r1 && ST_ty_is_float(r1)) {
                    if (r1->size == 4)
                        fprintf(out, "    cvtss2sd xmm1, xmm1\n");
                    fprintf(out, "    movsd [rbp%+d], xmm1\n", ST_ret_buf_off(in, 1));
                } else {
                    fprintf(out, "    mov [rbp%+d], rdx\n", ST_ret_buf_off(in, 1));
                }

                if (r0 && ST_ty_is_float(r0))
                    fprintf(out, "    movsd xmm0, [rbp%+d]\n", ST_ret_buf_off(in, 0));
                else
                    fprintf(out, "    mov rax, [rbp%+d]\n", ST_ret_buf_off(in, 0));
            } else if (ST_abi_ret_is_indirect(rc)) {
                if (ST_call_ret0_is_float(in))
                    fprintf(out, "    movsd xmm0, [rbp%+d]\n", ST_ret_buf_off(in, 0));
                else
                    fprintf(out, "    mov rax, [rbp%+d]\n", ST_ret_buf_off(in, 0));
            } else if (rc == 1 && in->ty && ST_ty_is_float(in->ty) && in->ty->size == 4)
                fprintf(out, "    cvtss2sd xmm0, xmm0\n");
        } break;
        case ST_IR_PHI:
            return;
        case ST_IR_COUNT:
            ST_todo("ST_IR_COUNT");
            break;
        case ST_IR_ALLOCA: {
            fprintf(out, "    lea rax, [rbp-%u]\n", in->alloca_.frame_off);
        } break;
        case ST_IR_LOAD: {
            ST_load(out, "rcx", in->load.addr);
            if (in->ty && ST_ty_is_float(in->ty)) {
                if (in->ty->size == 4) {
                    fprintf(out, "    movss xmm0, [rcx]\n");
                    fprintf(out, "    cvtss2sd xmm0, xmm0\n");
                } else {
                    fprintf(out, "    movsd xmm0, [rcx]\n");
                }
            } else
                ST_mem_load(out, in->ty);
        } break;
        case ST_IR_STORE: {
            if (in->ty && ST_ty_is_float(in->ty)) {
                ST_fload(out, "xmm0", in->store.v);
                ST_load(out, "rcx", in->store.addr);
                if (in->ty->size == 4) {
                    fprintf(out, "    cvtsd2ss xmm0, xmm0\n");
                    fprintf(out, "    movss [rcx], xmm0\n");
                } else {
                    fprintf(out, "    movsd [rcx], xmm0\n");
                }
            } else {
                ST_load(out, "rax", in->store.v);
                ST_load(out, "rcx", in->store.addr);
                if (in->store.addr->kind == ST_IR_ALLOCA && in->ty && in->ty->size &&
                    in->ty->size < 8) {
                    ST_int_narrow(out, in->ty);
                    fprintf(out, "    mov [rcx], rax\n");
                } else {
                    ST_mem_store(out, in->ty);
                }
            }
        } break;
        case ST_IR_ADDR: {
            ST_load(out, "rax", in->addr.base);
            if (in->addr.index) {
                ST_load(out, "rcx", in->addr.index);
                u32 _scale = in->addr.scale ? in->addr.scale : 1;
                if (_scale == 1 || _scale == 2 || _scale == 4 || _scale == 8) {
                    fprintf(out, "    lea rax, [rax + rcx*%u]\n", _scale);
                } else {
                    fprintf(out, "    imul rcx, %u\n", _scale);
                    fprintf(out, "    add rax, rcx\n");
                }
            }
            if (in->addr.offset)
                fprintf(out, "    lea rax, [rax + %d]\n", in->addr.offset);
        } break;
        case ST_IR_GLOBAL_ADDR:
            fprintf(out, "    lea rax, [rel "); ST_emit_sym(out, in->global_name); fprintf(out, "]\n");
            break;

        case ST_IR_MEMSET_ZERO: {
            ST_load(out, "rdx", in->memset_.addr);
            fprintf(out, "    push rdi\n");
            fprintf(out, "    mov rdi, rdx\n");
            fprintf(out, "    mov rcx, %u\n", in->memset_.size);
            fprintf(out, "    xor eax, eax\n");
            fprintf(out, "    rep stosb\n");
            fprintf(out, "    pop rdi\n");
        } break;
        case ST_IR_INLINE_ASM: {
            ST_string_t tmpl = in->inline_asm.tmpl;
            for (u32 k = 0; k < tmpl.len; k++) {
                u8 ch = tmpl.data[k];
                if (ch == 1 || ch == 2) {
                    b8 is_addr = ch == 2;
                    u32 idx = 0;
                    k++;
                    while (k < tmpl.len && tmpl.data[k] != 3) {
                        idx = idx * 10 + (u32)(tmpl.data[k] - '0');
                        k++;
                    }
                    ST_ir_inst_t *slot = in->inline_asm.refs.items[idx];
                    if (is_addr)
                        fprintf(out, "rbp-%u", slot->alloca_.frame_off);
                    else
                        fprintf(out, "[rbp-%u]", slot->alloca_.frame_off);
                } else {
                    fputc((int)ch, out);
                }
            }
        } break;

        default:
            break;
    }
    if (in->ty && in->ty->kind != ST_TY_VOID) {
        b8 is_call = in->kind == ST_IR_CALL || in->kind == ST_IR_CALL_INDIRECT;
        if (is_call ? ST_call_ret0_is_float(in) : ST_ty_is_float(in->ty))
            fprintf(out, "    movsd [rbp%+d], xmm0\n", ST_slot(in));
        else
            fprintf(out, "    mov [rbp%+d], rax\n", ST_slot(in));
    }
}

static ST_ir_inst_t *ST_phi_incoming(ST_ir_inst_t *in, ST_ir_block_t *from) {
    ST_forrange(0, in->phi.preds.count) {
        if (in->phi.preds.items[i] == from)
            return in->phi.values.items[i];
    }
    return NULL;
}

static void ST_generate_phi_copies(FILE *out, ST_ir_block_t *from, ST_ir_block_t *to) {
    for (ST_ir_inst_t *inst = to->first; inst; inst = inst->next) {
        if (inst->removed || inst->kind != ST_IR_PHI)
            continue;

        ST_ir_inst_t *v = ST_phi_incoming(inst, from);
        if (!v)
            continue;
        ST_load(out, "rax", v);
        fprintf(out, "push rax\n");
    }

    for (ST_ir_inst_t *inst = to->last; inst; inst = inst->prev) {
        if (inst->removed || inst->kind != ST_IR_PHI)
            continue;
        if (!ST_phi_incoming(inst, from))
            continue;
        fprintf(out, "pop rax\n");
        fprintf(out, "mov [rbp%+d], rax\n", ST_slot(inst));
    }
}

static b8 ST_edge_has_phi(ST_ir_block_t *to) {
    for (ST_ir_inst_t *inst = to->first; inst; inst = inst->next)
        if (!inst->removed && inst->kind == ST_IR_PHI)
            return 1;
    return 0;
}

static void ST_generate_term(FILE *out, ST_gen_ctx_t *ctx, ST_ir_block_t *b) {
    ST_ir_term_t *t = &b->term;
    switch (t->kind) {
        case ST_IR_TERM_RET: {
            if (t->rets.count > 2) {
                fprintf(out, "    mov r10, [rbp%+d]\n", -(i32)ctx->hidden_ret_off);
                ST_forrange(0, t->rets.count) {
		    if (t->rets.items[i]->ty && ST_ty_is_float(t->rets.items[i]->ty)) {
			ST_fload(out, "xmm0", t->rets.items[i]);
			fprintf(out, "    movsd [r10+%u], xmm0\n", 8u * i);
		    } else {
			ST_load(out, "rax", t->rets.items[i]);
			fprintf(out, "    mov [r10+%u], rax\n", 8u * i);
		    }
                }
                fprintf(out, "    mov rax, r10\n");
            } else {
                if (t->rets.count >= 1) {
                    if (t->rets.items[0]->ty && ST_ty_is_float(t->rets.items[0]->ty)) {
                        ST_fload(out, "xmm0", t->rets.items[0]);
                        if (t->rets.items[0]->ty->size == 4)
                            fprintf(out, "    cvtsd2ss xmm0, xmm0\n");
                    } else
                        ST_load(out, "rax", t->rets.items[0]);
                }
                if (t->rets.count >= 2) {
                    if (t->rets.items[1]->ty && ST_ty_is_float(t->rets.items[1]->ty)) {
                        ST_fload(out, "xmm1", t->rets.items[1]);
                        if (t->rets.items[1]->ty->size == 4)
                            fprintf(out, "    cvtsd2ss xmm1, xmm1\n");
                    } else
                        ST_load(out, "rdx", t->rets.items[1]);
                }
            }
            fprintf(out, "    leave\n");
            fprintf(out, "    ret\n");
        } break;
        case ST_IR_TERM_BR: {
            ST_generate_phi_copies(out, b, t->t_block);
            fprintf(out, "    jmp .bb%u\n", t->t_block->id);
        } break;
        case ST_IR_TERM_NONE:
            fprintf(stderr, "block .bb%u ('" ST_sv_fmt "') in function '" ST_sv_fmt
                             "' (declared at line %u) never got a terminator\n",
                    b->id, ST_sv_args(b->name), ST_sv_args(b->fn->name), b->fn->decl_line);
            ST_todo("ST_IR_TERM_NONE");
            break;
        case ST_IR_TERM_COND_BR: {
            ST_load(out, "rax", t->cond);
            fprintf(out, "    test rax, rax\n");
            if (ST_edge_has_phi(t->f_block)) {
                fprintf(out, "    jz .bb%u_edge_f\n", b->id);
                ST_generate_phi_copies(out, b, t->t_block);
                fprintf(out, "    jmp .bb%u\n", t->t_block->id);
                fprintf(out, "    .bb%u_edge_f:\n", b->id);
                ST_generate_phi_copies(out, b, t->f_block);
                fprintf(out, "    jmp .bb%u\n", t->f_block->id);

            } else {
                fprintf(out, "    jz .bb%u\n", t->f_block->id);
                ST_generate_phi_copies(out, b, t->t_block);
                fprintf(out, "    jmp .bb%u\n", t->t_block->id);
            }
        } break;
        case ST_IR_TERM_UNREACHABLE: {
            fprintf(out, "    ud2\n");
        } break;
    }
}

static u32 ST_layout_fn(ST_ir_fn_t *fn, ST_gen_ctx_t *ctx) {
    u32 cur = fn->next_value_id * 8u;

    ctx->fn = fn;
    ctx->hidden_ret_off = 0;
    if (fn->ty && ST_abi_ret_is_indirect(ST_abi_ret_slots(&fn->ty->rets))) {
        cur += 8;
        ctx->hidden_ret_off = cur;
    }

    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        for (ST_ir_inst_t *in = b->first; in; in = in->next) {
            if (in->removed)
                continue;
            if (in->kind == ST_IR_ALLOCA) {
                u32 align = in->alloca_.align ? in->alloca_.align : 8;
                u32 size = in->alloca_.size ? in->alloca_.size : 8;
                cur = (cur + align - 1) & ~(align - 1);
                cur += size;
                in->alloca_.frame_off = cur;
            } else if (in->kind == ST_IR_CALL) {
                u32 rc = ST_call_ret_count(in);
                if (rc >= 2) {
                    cur = (cur + 7u) & ~7u;
                    cur += rc * 8u;
                    in->call.ret_buf_offset = cur;
                }
            } else if (in->kind == ST_IR_CALL_INDIRECT) {
                u32 rc = ST_call_ret_count(in);
                if (rc >= 2) {
                    cur = (cur + 7u) & ~7u;
                    cur += rc * 8u;
                    in->call_ind.ret_buf_offset = cur;
                }
            }
        }
    }
    return cur;
}

static ST_string_t ST_nasm_local_label(ST_arena_t *arena, const char *prefix, u32 n) {
    char buf[64];
    i32 len = snprintf(buf, sizeof(buf), "%s%u", prefix, n);
    u8 *data = ST_arena_push(arena, (u64)len);
    memcpy(data, buf, (u64)len);
    return (ST_string_t){.data = data, .len = (u32)len};
}

static ST_string_t ST_nasm_qualified_label(ST_arena_t *arena, ST_string_t fn_name, ST_string_t local) {
    u64 total = fn_name.len + 1 + local.len;
    u8 *data = ST_arena_push(arena, total);
    memcpy(data, fn_name.data, fn_name.len);
    data[fn_name.len] = '.';
    memcpy(data + fn_name.len + 1, local.data, local.len);
    return (ST_string_t){.data = data, .len = (u32)total};
}

// @note: debug info for parameters. The lowering receives a parameter in one or more raw
// ABI pieces (a tag union or string arrives as several words, all named after the parameter)
// and then copies them into a stack slot of the parameter's full type. The debugger should
// see that slot, once, as the parameter - not the raw pieces plus a duplicate local.
static b8 ST_fn_has_inst_named(ST_ir_fn_t *fn, ST_ir_op_t kind, ST_string_t name) {
    ST_forrange(0, fn->blocks.count) {
        for (ST_ir_inst_t *in = fn->blocks.items[i]->first; in; in = in->next) {
            if (in->kind != kind)
                continue;
            ST_string_t n = kind == ST_IR_PARAM ? in->params.name : in->alloca_.name;
            if (ST_string_eq(n, name))
                return 1;
        }
    }
    return 0;
}

static b8 ST_dbg_fn_has_param(ST_dbg_info_t *dbg, u32 fn_idx, ST_string_t name) {
    ST_dbg_fn_t *f = &dbg->fns[fn_idx];
    for (u32 i = 0; i < f->n_vars; i++)
        if (f->vars[i].is_param && ST_string_eq(f->vars[i].name, name))
            return 1;
    return 0;
}

static void ST_generate_fn(FILE *out, ST_ir_fn_t *fn, ST_arena_t *arena,
                           ST_dbg_info_t *dbg) {
    ST_gen_ctx_t ctx;
    u32 extra = ST_layout_fn(fn, &ctx);
    ctx.next_int_arg = 0;
    ctx.next_float_arg = 0;
    ctx.next_stack_arg = 0;
    u32 frame = (extra + 15) & ~15u;
    fprintf(out, "\n"); ST_emit_sym(out, fn->name); fprintf(out, ":\n");
    fprintf(out, "    push rbp\n");
    fprintf(out, "    mov rbp, rsp\n");
    fprintf(out, "    sub rsp, %u\n", frame);
    if (ctx.hidden_ret_off)
        fprintf(out, "    mov [rbp%+d], rdi\n", -(i32)ctx.hidden_ret_off);

    ST_string_t sym = ST_sym_name(fn->name);
    u32 fn_idx = 0;
    if (dbg) {
        u32 file_idx = ST_dbg_intern_file(arena, dbg, fn->file);
        fn_idx = ST_dbg_add_fn(arena, dbg, fn->name, sym, file_idx, fn->decl_line);
    }

    ST_forrange(0, fn->blocks.count) {
        ST_ir_block_t *b = fn->blocks.items[i];
        fprintf(out, "    .bb%u:\n", b->id);
        for (ST_ir_inst_t *in = b->first; in; in = in->next) {
            if (dbg && in->line) {
                ST_string_t local_label = ST_nasm_local_label(arena, "Ldbgrow_", dbg->n_rows);
                fprintf(out, "." ST_sv_fmt ":\n", ST_sv_args(local_label));
                ST_string_t qualified =
                    ST_nasm_qualified_label(arena, sym, local_label);
                ST_dbg_add_row(arena, dbg, qualified, dbg->fns[fn_idx].decl_file_idx, in->line,
                              in->col, fn_idx);
            }
            if (dbg) {
                if (in->kind == ST_IR_PARAM) {
                    if (!ST_fn_has_inst_named(fn, ST_IR_ALLOCA, in->params.name))
                        ST_dbg_add_var(arena, dbg, fn_idx, in->params.name, in->ty, ST_slot(in), 1);
                } else if (in->kind == ST_IR_ALLOCA) {
                    // the first slot named like a parameter *is* that parameter; a later
                    // slot of the same name is a shadowing local
                    b8 is_param = ST_fn_has_inst_named(fn, ST_IR_PARAM, in->alloca_.name) &&
                                  !ST_dbg_fn_has_param(dbg, fn_idx, in->alloca_.name);
                    ST_dbg_add_var(arena, dbg, fn_idx, in->alloca_.name, in->ty->inner,
                                  -(i32)in->alloca_.frame_off, is_param);
                }
            }
            ST_generate_inst(out, &ctx, in);
        }
        ST_generate_term(out, &ctx, b);
    }

    if (dbg) {
        ST_string_t end_local = ST_nasm_local_label(arena, "Ldbgend_", fn_idx);
        fprintf(out, "." ST_sv_fmt ":\n", ST_sv_args(end_local));
        ST_string_t qualified_end = ST_nasm_qualified_label(arena, sym, end_local);
        ST_dbg_set_fn_end_label(dbg, fn_idx, qualified_end);
    }
}

static b8 ST_nasm_generate_linux(FILE *out, ST_ir_module_t *m, ST_string_t src, ST_string_t file,
                    b8 emit_entry, ST_dbg_info_t *dbg) {
    ST_unused(src);
    ST_unused(file);
    if (out == NULL)
        out = stdout;
    ST_rename_main = emit_entry;
    fprintf(out, "BITS 64\n");
    ST_generate_strs(out, m);
    ST_generate_tinfos(out, m);
    ST_generate_globals(out, m, dbg);
    fprintf(out, "section .text\n");
    ST_forrange(0, m->fns.count) {
        ST_ir_fn_t *fn = m->fns.items[i];
        if (fn->is_extern) {
            b8 asan_provided = fn->name.len > 7 && memcmp(fn->name.data, "__asan_", 7) == 0;
            if (!asan_provided) {
                fprintf(out, "extern "); ST_emit_sym(out, fn->name); fprintf(out, "\n");
            }
            continue;
        }
        if (fn->is_pub) {
            fprintf(out, "global "); ST_emit_sym(out, fn->name); fprintf(out, "\n");
        }
        ST_generate_fn(out, fn, m->arena, dbg);
    }
    if (emit_entry) {
        ST_ir_fn_t *main_fn = ST_ir_module_find_fn(m, ST_cstr_to_str("main"));
        b8 main_wants_args = main_fn && main_fn->ty && main_fn->ty->params.count == 1;

        fprintf(out, "\nglobal main\n");
        fprintf(out, "\nmain:\n");
        if (main_wants_args) {
            fprintf(out, "      push rbp\n");
            fprintf(out, "      mov rbp, rsp\n");
            fprintf(out, "      push rbx\n");
            fprintf(out, "      push r12\n");
            fprintf(out, "      push r13\n");
            fprintf(out, "      push r14\n");
            fprintf(out, "      push r15\n");
            fprintf(out, "      sub rsp, 8\n");
            fprintf(out, "      mov r12, rdi                 ; argc\n");
            fprintf(out, "      mov r13, rsi                 ; argv\n");
            fprintf(out, "      mov rax, r12\n");
            fprintf(out, "      imul rax, 16\n");
            fprintf(out, "      sub rsp, rax                 ; argc * sizeof(string)\n");
            fprintf(out, "      mov r14, rsp                 ; args array base\n");
            fprintf(out, "      xor r15, r15                 ; i = 0\n");
            fprintf(out, ".argv_loop:\n");
            fprintf(out, "      cmp r15, r12\n");
            fprintf(out, "      jge .argv_done\n");
            fprintf(out, "      mov rbx, [r13 + r15*8]       ; argv[i]\n");
            fprintf(out, "      mov rax, rbx\n");
            fprintf(out, "      xor rcx, rcx\n");
            fprintf(out, ".argv_strlen:\n");
            fprintf(out, "      cmp byte [rax], 0\n");
            fprintf(out, "      je .argv_strlen_done\n");
            fprintf(out, "      inc rax\n");
            fprintf(out, "      inc rcx\n");
            fprintf(out, "      jmp .argv_strlen\n");
            fprintf(out, ".argv_strlen_done:\n");
            fprintf(out, "      mov rax, r15\n");
            fprintf(out, "      imul rax, 16\n");
            fprintf(out, "      mov [r14 + rax], rbx          ; .ptr\n");
            fprintf(out, "      mov [r14 + rax + 8], rcx      ; .len\n");
            fprintf(out, "      inc r15\n");
            fprintf(out, "      jmp .argv_loop\n");
            fprintf(out, ".argv_done:\n");
            fprintf(out, "      mov rdi, r14                 ; args.ptr\n");
            fprintf(out, "      mov rsi, r12                 ; args.len\n");
            fprintf(out, "      call storth_main\n");
            fprintf(out, "      lea rsp, [rbp-40]\n");
            fprintf(out, "      pop r15\n");
            fprintf(out, "      pop r14\n");
            fprintf(out, "      pop r13\n");
            fprintf(out, "      pop r12\n");
            fprintf(out, "      pop rbx\n");
            fprintf(out, "      pop rbp\n");
            fprintf(out, "      ret\n");
        } else {
            fprintf(out, "      jmp storth_main\n");
        }
    }
    return 1;
}


b8 ST_nasm_generate(FILE *out, ST_ir_module_t *m, ST_string_t src,
                    ST_string_t file, b8 emit_entry, b8 debug_info)
{
    ST_dbg_info_t dbg = {0};
    dbg.arena = m->arena;
    b8 ok = ST_nasm_generate_linux(out, m, src, file, emit_entry, &dbg);
    if (ok && debug_info) {
        char comp_dir[4096];
        if (!getcwd(comp_dir, sizeof(comp_dir)))
            comp_dir[0] = 0;
        ST_dwarf_emit(out, &dbg, comp_dir);
    }
    if (ok)
        ST_dwarf_emit_nasm_asan_lines(out, &dbg);
    return ok;
}
