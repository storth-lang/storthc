enum Type_Expression_Kind : u8 {
    NAME;
    PTR;
    ARRAY;
    FN;
    TYPEOF;
    GENERIC_INST;
}

enum Expression_Kind : u8 {
    INT;
    FLOAT;
    STR;
    CHAR;
    BOOL;
    NULL;
    IDENT;
    UNARY;
    BINARY;
    CALL;
    FIELD;
    INDEX;
    CAST;
    STRUCT_LIT;
    ARRAY_NEW;
    SIZEOF;
    TYPEOF;
    TYPEINFO;
    KIND;
    CSTR;
    FIELDS;
    ASM;
    STR_FROM_RAW;
    PACK_FOLD;
    TRAIT_IMPL;
    CODE_LOC;
    COUNT;
}

enum Statment_Kind : u8 {
    EXPR;
    DECL;
    ASSIGN;
    MULTI_BIND;
    IF;
    SWITCH;
    WHILE;
    FOR_RANGE;
    FOR_ARRAY;
    RETURN;
    BLOCK;
    EXPANSION;
    SPLICE;
    DEFER;
    BREAK;
    CONTINUE;
    LABEL;
    GODOWN;
    PACK_EXPAND;
    NESTED_FN;
    COUNT;
}

struct Row_Field{
    name: string;
    te: *Type_Expression;
    loc: Source_Code_Location;
}

struct Field_Init {
    name: string;
    value: *Expression;
    loc: Source_Code_Location;
}

struct Field_Spec {
    name: string;
    te: Type_Expression;
    anon: *Declaration;
    loc: Source_Code_Location;
}

struct Variant_Spec {
    name: string;
    value: *Expression;
    payload: *Type_Expression;
    loc: Source_Code_Location;
    computed: i64;    // resolved constant value, filled in by semantic analysis
    has_computed: bool; // whether 'computed' has been filled in yet
}

struct Parameter {
    name: string;
    te: *Type_Expression;
    def: *Expression;
    loc: Source_Code_Location;
    is_pack: bool;  // 'name: any...'
    is_const: bool; // 'name :: T' caller's argument must be a compile-time constant
    is_type_param: bool;
}

struct Where_Clause {
    witness_name: string;
    trait_name: string;
    trait_args: [..]Type_Expression;
    loc: Source_Code_Location;
}

struct Function_Signature {
    params: [..]Parameter;
    rets: [..]Type_Expression;
    has_ret_ann: bool;
    is_variadic: bool;   // raw C-ABI '...' (extern only)
    has_any_pack: bool;  // trailing 'name: any...' (non-extern; collected into an array)
    has_generic_pack: bool; // trailing 'name: $T...' (comptime; one synthetic param per call-site arg)
    is_noreturn: bool;
    generics: [..]string;
    wheres: [..]Where_Clause;
}

struct Argument {
    name: string;
    value: *Expression;
    is_pack_spread: bool;
}

struct Type_Expression {
    kind: Type_Expression_Kind;
    loc: Source_Code_Location;
    name: string;
    module_alias: string;
    inner: *Type_Expression;
    count_expr: *Expression;
    is_dynamic: bool;
    fn_params: [..]Type_Expression;
    fn_rets  : [..]Type_Expression;
    fn_is_variadic: bool;
    fn_has_any_pack: bool;
    fn_is_noreturn: bool;
    fn_is_closure: bool;
    fn_closure_ref: bool;
    is_generic_param: bool;
    is_body: bool;
    is_negeated_constraint: bool;
    generic_constraints: [..]Type_Expression;; // '$T(A | B)'
    row_fields: [..]Row_Field;
    has_row: bool;
    row_open: bool;
    row_is_union: bool;
    generic_args: [..]Type_Expression;
    typeof_operand: *Expression;
    resolved: *Type;
    pinned: bool;
}

struct Expression {
    kind : Expression_Kind;
    ty: Type;
    loc: Source_Code_Location;
    from_module: bool;
    is_generic_param: bool;
    val : struct #union {
        ival: i64;
        fval: i64;
        sval: string;
        name: string;
        unary: struct #union {
            op: string;
            operand: *Expression;
            ovl_fn: string; // mangled 'op_neg' function visible here, if any
            implicit_recv: bool;
        };
        binary: struct #union {
            op: string;
            l: *Expression;
            r: *Expression;
            ovl_fn: string;
            ovl_fn2: string;
        };
        call: struct #union {
            calle: *Expression;
            args: [..]Argument;
        };
        field : struct #union {
            base: *Expression;
            name: string;
            ufcs_name: string;
            implicit_payload: bool;
            tag_only: bool;
        };
        index : struct #union {
            base: *Expression;
            index: *Expression;
            ovl_fn: string; // @note: mangled 'op_index' function visible here, if any
        };
        casting: struct #union {
            operand: *Expression;
            to: *Type_Expression;
        };
        struct_lit: struct #union {
            type_name: string;
            generic_args: [..]Type_Expression;
            inits: [..]Field_Init;
            is_bracket_lit: bool;
            synth_variant: bool;
            generic_impl_methods: [..]string;
            generic_impl_names: [..]string;
        };
        array_new: struct #union {
            te: *Type_Expression;
        };
        tyop: struct #union {
            te: *Type_Expression;
            operand: *Expression;
            is_align: bool;
            as_value: bool;
        };
        pack_fold: struct #union {
            pack_name: string;
            op: string;
        }; // '(args OP ...)'
        trait_impl: struct #union{
            trait_name: string;
            trait_args: [..]Type_Expression;
            body: [..]Statment;
        };
    };
}

struct Statment {
    kind: Statment_Kind;
    loc: Source_Code_Location;
    val: struct #union {
        expr: *Expression;
        decl: struct {
            name: string;
            te: Type_Expression;
            init: Expression;
            is_static: bool;
            is_const: bool;
        };
        assign: struct {
            lhs: *Expression;
            rhs: *Expression;
            op: string;
            ovl_fn: string;
        };
        multi: struct {
            names: []string;
            values: Expression;
            declare: bool;
        };
        if_: struct {
            cond: *Expression;
            else_stmt: *Statment;
        };
        switch_: struct {
            cond: *Expression;
            cases: Cases;
            exhaustive: bool;
        } ;
        while_: struct {
            cond: *Expression;
            body: [..]Statment;
        };
        for_range: struct {
            iter: string;
            loc: *Expression;
            hi: *Expression;
            iter_te: *Type_Expression;
            inclusive: bool;
            body: [..]Statment;
        };
        for_array: struct {
            iter: string;
            spec_iter: string;
            target: *Expression;
            deref_iter: bool;
            ref_iter: bool;
            body: [..]Statment;
        };
        ret: struct {
            values: [..]Expression;
        };
        block: [..]Statment;
        defer_stmt: *Statment;
        nested_fn: *Declaration;
        label_: string;
    };
}

struct Capture {
    name: string;
    by_ref: bool;
    loc: Source_Code_Location;
    src: *Expression;
    is_init: bool;
    te: *Type_Expression;
}


enum Declaration_Kind : u8 {
    STRUCT;
    ENUM;
    TAG_UNION;
    CONST;
    TYPE_ALIAS;
    EXTERN_FN;
    EXTERN_VAR;
    GLOBAL;
    FN;
    IMPORT;
    TRAIT;
    COUNT;
}

enum Packing : u8 {
    DEFAULT;
    C;
    PACKED;
}

struct Declaration {
    kind: Declaration_Kind;
    name: string;
    display_name: string;
    file: string;
    is_pub: bool;
    loc: Source_Code_Location;
    sema_sym: *void;
    val: struct #union {
        struct_: struct {
            packing: Packing;
            is_union: bool; // 'struct Foo #union { .. }': C union layout, all fields at offset 0
            fields: [..]Field_Spec;
            generics: [..]string;
            closure_fn: string;
            closure_ref: bool;
            closure_erased: bool;
        };
        enum_: struct {
            is_flag: bool;
            ty: Type_Expression;
            variants: [..]Variant_Spec;
        };
        tag_union: struct {
            variants: [..]Variant_Spec;
            generics: [..]string;
        };
        const_: struct {
            te: *Type_Expression;
            value: Expression;
        };
        type_alias: struct {
            te: *Type_Expression; // 'using NAME <type expr>;'
        };
        extern_fn: struct {
            sig: Function_Signature;
        };
        extern_var: struct {
            te: *Type_Expression;
        };
        global_: struct {
            te: *Type_Expression;
            init: *Expression;
        };
        func: struct {
            sig: Function_Signature;
            body: [..]Statment;
            is_prototype: bool;
            had_pack: bool;
            pack_name: string;
            pack_count: u32;
            has_bound_str: bool;
            bound_str_param: string;
            bound_str_value: string;
            has_call_site: bool;
            is_method: bool;
            is_lambda: bool;
            closure_glue: bool;
            lambda_done: bool;
            caps: [..]Capture;
            self_te: *Type_Expression;
            where_static_params: [..]string;
            where_static_syms: [..]string;
            loc: Source_Code_Location;
            decl_block_id: u32;
        };
        import: struct {
            module_name: string;
            alias: string;
        };
        trait_: struct {
            generics: [..]string;
            self_alias: string;
            methods: [..]Trait_Methods;
            self_typ: *Type_Expression;
        };
    };
}

struct Trait_Methods {
    name: string;
    sig: Function_Signature;
    loc: Source_Code_Location;
}

struct Case {
    values: [..]Expression;
    body: [..]Statment;
    loc: Source_Code_Location;
}
