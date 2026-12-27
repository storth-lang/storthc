#ifndef ST_PRIMITIVE_H
#define ST_PRIMITIVE_H

#define ST_KEYWORD_LIST                                                                            \
    ST_KEYWORD(ST_kfn, "fn")                                                                       \
    ST_KEYWORD(ST_kstruct, "struct")                                                               \
    ST_KEYWORD(ST_kenum, "enum")                                                                   \
    ST_KEYWORD(ST_kextern, "extern")                                                               \
    ST_KEYWORD(ST_knull, "null")                                                                   \
    ST_KEYWORD(ST_kif, "if")                                                                       \
    ST_KEYWORD(ST_kelse, "else")                                                                   \
    ST_KEYWORD(ST_kwhile, "while")                                                                 \
    ST_KEYWORD(ST_kfor, "for")                                                                     \
    ST_KEYWORD(ST_kcast, "cast")                                                                   \
    ST_KEYWORD(ST_ktype_of, "type_of")                                                             \
    ST_KEYWORD(ST_ktype_info, "type_info")                                                         \
    ST_KEYWORD(ST_ksizeof, "sizeof")                                                               \
    ST_KEYWORD(ST_kand, "and")                                                                     \
    ST_KEYWORD(ST_kor, "or")                                                                       \
    ST_KEYWORD(ST_knot, "not")                                                                     \
    ST_KEYWORD(ST_kdefault, "default")                                                             \
    ST_KEYWORD(ST_kenum_flag, "enum_flag")                                                         \
    ST_KEYWORD(ST_kunion, "union")                                                                 \
    ST_KEYWORD(ST_kcase, "case")                                                                   \
    ST_KEYWORD(ST_kreturn, "return")                                                               \
    ST_KEYWORD(ST_kusing, "using")                                                                 \
    ST_KEYWORD(ST_kbreak, "break")                                                                 \
    ST_KEYWORD(ST_kcontinue, "continue")                                                           \
    ST_KEYWORD(ST_kdefer, "defer")                                                                 \
    ST_KEYWORD(ST_ktrue, "true")                                                                   \
    ST_KEYWORD(ST_kfalse, "false")                                                                 \
    ST_KEYWORD(ST_kconst, "const")                                                                 \
    ST_KEYWORD(ST_kstatic, "static")                                                               \
    ST_KEYWORD(ST_klabel, "label")                                                                 \
    ST_KEYWORD(ST_kgoto, "goto")

typedef enum {
#define ST_KEYWORD(e, s) e,
    ST_KEYWORD_LIST
#undef ST_KEYWORD
        ST_KEYWORD_COUNT,
} ST_keyword_t;

#define ST_TYPE_LIST                                                                               \
    ST_TYPE(ST_ti8, "i8")                                                                          \
    ST_TYPE(ST_ti16, "i16")                                                                        \
    ST_TYPE(ST_ti32, "i32")                                                                        \
    ST_TYPE(ST_ti64, "i64")                                                                        \
    ST_TYPE(ST_tu8, "u8")                                                                          \
    ST_TYPE(ST_tu16, "u16")                                                                        \
    ST_TYPE(ST_tu32, "u32")                                                                        \
    ST_TYPE(ST_tu64, "u64")                                                                        \
    ST_TYPE(ST_tf32, "f32")                                                                        \
    ST_TYPE(ST_tf64, "f64")                                                                        \
    ST_TYPE(ST_tf128, "f128")                                                                      \
    ST_TYPE(ST_tchar, "char")                                                                      \
    ST_TYPE(ST_tvoid, "void")                                                                      \
    ST_TYPE(ST_tany, "any")                                                                        \
    ST_TYPE(ST_tbool, "bool")                                                                      \
    ST_TYPE(ST_tstring, "string")                                                                  \
    ST_TYPE(ST_tsrc_loc, "Source_Code_Location")

typedef enum {
#define ST_TYPE(e, s) e,
    ST_TYPE_LIST
#undef ST_TYPE
        ST_TYPE_COUNT,
} ST_type_t;

#define ST_DIRECTIVE_LIST                                                                          \
    ST_DIRECTIVE(ST_dimport, "#import")                                                            \
    ST_DIRECTIVE(ST_dload, "#load")                                                                \
    ST_DIRECTIVE(ST_dscope_file, "#scope_file")                                                    \
    ST_DIRECTIVE(ST_dscope_export, "#scope_export")                                                \
    ST_DIRECTIVE(ST_dscope_push, "#scope_push")                                                    \
    ST_DIRECTIVE(ST_dscope_pop, "#scope_pop")                                                      \
    ST_DIRECTIVE(ST_dasm, "#asm")                                                                  \
    ST_DIRECTIVE(ST_dbody, "#body")                                                                \
    ST_DIRECTIVE(ST_dcaller_location, "#caller_location")                                          \
    ST_DIRECTIVE(ST_dcomp_error, "#comp_error")                                                    \
    ST_DIRECTIVE(ST_dfields, "#fields")                                                            \
    ST_DIRECTIVE(ST_dif, "#if")                                                                    \
    ST_DIRECTIVE(ST_delse, "#else")                                                                \
    ST_DIRECTIVE(ST_dcase, "#case")                                                                \
    ST_DIRECTIVE(ST_ddefault, "#default")                                                          \
    ST_DIRECTIVE(ST_dfor, "#for")                                                                  \
    ST_DIRECTIVE(ST_dcomptime, "#comptime")                                                        \
    ST_DIRECTIVE(ST_dpad, "#pad")                                                                  \
    ST_DIRECTIVE(ST_dpack, "#pack")                                                                \
    ST_DIRECTIVE(ST_dunion, "#union")

typedef enum {
#define ST_DIRECTIVE(e, s) e,
    ST_DIRECTIVE_LIST
#undef ST_DIRECTIVE
        ST_DIRECTIVE_COUNT,
} ST_directive_t;

#define ST_NAME_TYPE_INFO "Type_Info"
#define ST_NAME_MEMBER_INFO "Member_Info"

extern const char *ST_directive_names[ST_DIRECTIVE_COUNT];
extern const char *ST_type_names[ST_TYPE_COUNT];
extern const char *ST_keyword_names[ST_KEYWORD_COUNT];

#endif
