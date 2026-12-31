#ifndef ST_CHASM_H
#define ST_CHASM_H

#include "../middle/st_ir.h"
#include "../utils/st_diagnostic.h"

b8 ST_chasm_generate(FILE *out, ST_ir_module_t *m, ST_string_t src,
                     ST_string_t file, b8 emit_entry, b8 debug_info);

b8 ST_chasm_assemble(const char *asm_path, const char *obj_path);

#endif
