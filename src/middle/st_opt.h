#ifndef ST_OPT_H
#define ST_OPT_H

#include "st_ir.h"

typedef struct {

    u32 fns_removed;
    u32 externs_removed;
    u32 globals_removed;
    u32 strs_removed;
    u32 tinfos_removed;

    u32 branches_folded;
    u32 blocks_removed;
    u32 phis_simplified;
    u32 insts_removed;

    u32 stores_dead_alloca;
    u32 stores_dead_live;
    u32 stores_overwritten;
    u32 memsets_removed;

    u32 loads_forwarded;

    u32 alias_queries;
    u32 alias_no, alias_may, alias_partial, alias_must;
    u32 rounds;
} ST_opt_stats_t;

typedef struct {
    b8 module_dce;
    b8 fn_dce;
    b8 dse;
    b8 forward_loads;
    b8 keep_root_pub;
    b8 verify;
    ST_opt_stats_t stats;
} ST_opt_t;

void ST_opt_default(ST_opt_t *o);

b8 ST_opt_run(ST_ir_module_t *m, ST_opt_t *o);

void ST_opt_print_stats(FILE *out, ST_opt_t *o);

typedef enum {
    ST_ALIAS_NO,
    ST_ALIAS_MAY,
    ST_ALIAS_PARTIAL,
    ST_ALIAS_MUST,
} ST_alias_result_t;

typedef struct ST_alias_t ST_alias_t;

ST_alias_t *ST_alias_build(ST_ir_module_t *m, ST_ir_fn_t *fn);
void ST_alias_free(ST_alias_t *a);

ST_alias_result_t ST_alias_query(ST_alias_t *a, ST_ir_inst_t *pa, u32 a_size, ST_ir_inst_t *pb,
                                 u32 b_size);

b8 ST_alias_alloca_escapes(ST_alias_t *a, ST_ir_inst_t *alloca_inst);

#endif
