local group = vim.api.nvim_create_augroup("StorthSyntax", { clear = true })

local keywords = [==[fn\|return\|if\|else\|while\|for\|defer\|break\|continue\|static\|union\|impl\|struct\|enum\|pub\|extern\|using\|trait\|enum_flag\|tag_union\|type_info\|noreturn\|cast\|sizeof\|align_of\|type_of\|kind\|cstr\|fields\|str_from_raw\|case\|goto\|label\|default\|where\|self\|xx\|not\|and\|or\|inline\|const]==]
local types = [==[i8\|i16\|i32\|i64\|u8\|u16\|u32\|u64\|f32\|f64\|f128\|bool\|char\|string\|void\|any\|va_list\|Location\|Self\|Co\|CoTask]==]

local rules = {
    [==[match storthDeclaredName /\%([.$#@]\)\@<!\%(\<\%(case\|default\)\s\+\)\@<!\<\h\w*\>\ze\s*\%(,\s*\h\w*\s*\)*:/]==],
    [==[match storthConstant /\%([.$#@]\)\@<!\<[A-Z][A-Z0-9_]\+\>/]==],
    [==[match storthType /\%([.$#@]\)\@<!\<[A-Z]\w*[a-z]\w*\>/]==],
    [==[match storthType /\$\h\w*/]==],
    "match storthType /\\.\\@<!\\<\\%(" .. types .. "\\)\\>/",
    [==[match storthBuiltin /\.\@<!\<\%(co_resume\|co_done\|co_free\)\>/]==],
    [==[match storthConstant /\.\@<!\<\%(true\|false\|null\)\>/]==],
    "match storthKeyword /\\.\\@<!\\<\\%(" .. keywords .. "\\)\\>\\%(\\s*:\\)\\@!/",
    [==[match storthKeyword /\<co\ze\s\+fn\>/]==],
    [==[match storthKeyword /\.\@<!\<yield\ze\s*(/]==],
    [==[match storthLabel /\%(\<\%(goto\|label\)\s\+\)\@<=\h\w*/]==],
    [==[match storthTypeName /\%(\<\%(struct\|enum\|enum_flag\|tag_union\|trait\|union\)\s\+\)\@<=\h\w*/]==],
    [==[match storthFunction /\%(\<fn\s\+\)\@<=\h\w*/]==],
    [==[match storthOperator /->\|::\|:=\|\.\.\.\|\.\.=\|\.\.\|<<\|>>\|&&\|||\|[-+*\/%=<>!&|^~]=\?/]==],
    [==[match storthDirective /#\h\w*/]==],
    [==[match storthAttribute /@\h\w*/]==],
    [==[match storthBuiltinAttribute /@\%(format\)\>/]==],
    [==[match storthNumber /\<\d[0-9_]*\>/]==],
    [==[match storthNumber /\<0[xX][0-9a-fA-F_]\+\>/]==],
    [==[match storthNumber /\<0[bB][01_]\+\>/]==],
    [==[match storthNumber /\<0[oO][0-7_]\+\>/]==],
    [==[match storthFloat /\<\d[0-9_]*\.\d[0-9_]*\%([eE][-+]\?\d\+\)\?\>/]==],
    [==[match storthFloat /\<\d[0-9_]*[eE][-+]\?\d\+\>/]==],
    [==[match storthEscape /\\\%(x\x\x\|[nrt0\\'"abfv]\)/ contained]==],
    [==[match storthPlaceholder /{[^{}"]*}/ contained]==],
    [==[region storthString start=/"/ skip=/\\\\\|\\"/ end=/"/ oneline contains=storthEscape,storthPlaceholder]==],
    [==[region storthChar start=/'/ skip=/\\\\\|\\'/ end=/'/ oneline contains=storthEscape]==],
    [==[keyword storthTodo TODO FIXME XXX TASK NOTE BUG contained]==],
    [==[match storthComment /\/\/.*/ contains=storthTodo,@Spell]==],
    [==[match storthDocComment /\/\/\/.*/ contains=storthTodo,@Spell]==],
    [==[region storthComment start=/\/\*/ end=/\*\// contains=storthTodo,@Spell]==],
}

local links = {
    storthDeclaredName = "Identifier",
    storthKeyword = "Keyword",
    storthType = "Type",
    storthTypeName = "Type",
    storthConstant = "Constant",
    storthLabel = "Constant",
    storthDirective = "PreProc",
    storthFunction = "Function",
    storthAttribute = "PreProc",
    storthBuiltinAttribute = "Special",
    storthBuiltin = "Special",
    storthOperator = "Operator",
    storthNumber = "Number",
    storthFloat = "Float",
    storthString = "String",
    storthChar = "Character",
    storthEscape = "SpecialChar",
    storthPlaceholder = "Special",
    storthComment = "Comment",
    storthDocComment = "SpecialComment",
    storthTodo = "Todo",
}

local function highlight()
    vim.cmd("syntax clear")
    vim.cmd("syntax case match")
    for _, rule in ipairs(rules) do
        vim.cmd("syntax " .. rule)
    end
    for name, target in pairs(links) do
        vim.api.nvim_set_hl(0, name, { link = target, default = true })
    end
    vim.b.current_syntax = "storth"
end

local OPENERS = { ["("] = true, ["["] = true, ["{"] = true }
local CLOSERS = { [")"] = true, ["]"] = true, ["}"] = true }
local generation = (vim.g.storth_generation or 0) + 1
vim.g.storth_generation = generation
local contexts = {}

local function scan(text, lnum, state, stop)
    local stack, block = state.stack, state.block
    local last_col, last_ch, unterminated = 0, nil, false
    local i, n = 1, #text
    while i <= n do
        if stop and i >= stop then
            break
        end
        local c = text:sub(i, i)
        local nxt = text:sub(i + 1, i + 1)
        if block then
            local j = text:find("*/", i, true)
            if j then
                block = nil
                i = j + 2
            else
                i = n + 1
            end
        elseif c == "/" and nxt == "/" then
            break
        elseif c == "/" and nxt == "*" then
            block = { line = lnum, col = i }
            i = i + 2
        elseif c == '"' or c == "'" then
            local j, closed = i + 1, false
            while j <= n do
                local d = text:sub(j, j)
                if d == "\\" then
                    j = j + 2
                elseif d == c then
                    closed = true
                    break
                else
                    j = j + 1
                end
            end
            last_col, last_ch = math.min(j, n), c
            unterminated = not closed
            i = j + 1
        else
            if OPENERS[c] then
                stack = { parent = stack, line = lnum, col = i, ch = c }
            elseif CLOSERS[c] and stack then
                stack = stack.parent
            end
            if not c:match("%s") then
                last_col, last_ch = i, c
            end
            i = i + 1
        end
    end
    return { stack = stack, block = block }, { last_col = last_col, last_ch = last_ch, unterminated = unterminated }
end

local function context(buf)
    local ctx = contexts[buf]
    if ctx and ctx.generation == generation then
        return ctx
    end
    ctx = { generation = generation, states = { [1] = {} }, infos = {}, valid = 1 }
    contexts[buf] = ctx
    vim.api.nvim_buf_attach(buf, false, {
        on_lines = function(_, _, _, first)
            if ctx.generation ~= generation then
                return true
            end
            ctx.valid = math.min(ctx.valid, first + 1)
        end,
        on_reload = function()
            ctx.valid = 1
        end,
        on_detach = function()
            contexts[buf] = nil
        end,
    })
    return ctx
end

local function make_view(buf)
    local ctx = context(buf)
    local view = {}
    function view.text(l)
        return vim.api.nvim_buf_get_lines(buf, l - 1, l, false)[1] or ""
    end
    function view.state(l)
        while ctx.valid < l do
            local at = ctx.valid
            ctx.states[at + 1], ctx.infos[at] = scan(view.text(at), at, ctx.states[at])
            ctx.valid = at + 1
        end
        return ctx.states[l]
    end
    function view.info(l)
        view.state(l + 1)
        return ctx.infos[l]
    end
    function view.stack_at(l, col)
        return (scan(view.text(l), l, view.state(l), col))
    end
    return view
end

local function chain(node)
    local list = {}
    while node do
        table.insert(list, 1, node)
        node = node.parent
    end
    return list
end

local function width(text, upto)
    return vim.fn.strdisplaywidth(text:sub(1, upto))
end

local function is_code_line(view, l)
    local text = view.text(l)
    local first = text:match("^%s*(.*)")
    return first ~= "" and first:sub(1, 2) ~= "//" and first:sub(1, 2) ~= "/*" and not view.state(l).block
end

local function prev_code_line(view, l)
    for p = l - 1, 1, -1 do
        if is_code_line(view, p) then
            return p
        end
    end
end

local function continues(view, l)
    local first = view.text(l):match("^%s*(.)")
    if not first or first == "@" or first == "#" or first == "$" then
        return false
    end
    local info = view.info(l)
    return info.last_col > 0 and not info.unterminated and info.last_ch:match("[-+*/%%=<>|&^]") ~= nil
end

local function stmt_indent(view, l, col)
    while true do
        local opens = chain(view.state(l).stack)
        local enclosing = chain(view.stack_at(l, col).stack)
        local target
        for _, p in ipairs(opens) do
            if (p.ch == "(" or p.ch == "[") and not vim.tbl_contains(enclosing, p) then
                target = p
                break
            end
            for _, e in ipairs(enclosing) do
                if e.line == p.line and e.col == p.col then
                    target = nil
                end
            end
        end
        if not target then
            break
        end
        l, col = target.line, target.col
    end
    while true do
        local p = prev_code_line(view, l)
        if p and continues(view, p) then
            l = p
        else
            break
        end
    end
    return vim.fn.indent(l)
end

local function calculate(buf, l)
    local view = make_view(buf)
    local sw = vim.fn.shiftwidth()
    local text = view.text(l)
    local fnb = #text:match("^%s*") + 1
    local state = view.state(l)
    local lead = text:sub(fnb, fnb)
    if state.block then
        local start = state.block
        local origin = view.text(start.line)
        if lead == "*" and origin:sub(start.col, start.col + 1) == "/*" then
            return width(origin, start.col - 1) + 1
        end
        return -1
    end
    local open = state.stack
    local closer = CLOSERS[lead] ~= nil
    local in_brace = open == nil or open.ch == "{"
    local base
    if open == nil then
        base = 0
    elseif open.ch == "{" then
        base = stmt_indent(view, open.line, open.col) + (closer and 0 or sw)
    elseif closer then
        base = stmt_indent(view, open.line, open.col)
    else
        local origin = view.text(open.line)
        local rest = origin:sub(open.col + 1)
        local skipped = #rest:match("^[ \t]*")
        local after = rest:sub(skipped + 1)
        if after ~= "" and after:sub(1, 2) ~= "//" then
            base = width(origin, open.col + skipped)
        else
            base = stmt_indent(view, open.line, open.col) + sw
        end
    end
    if in_brace and not closer then
        local word = text:sub(fnb)
        local special = word:match("^{") or word:match("^else%f[%W]") or word:match("^case%f[%W]")
            or word:match("^default%f[%W]") or word:match("^#else%f[%W]") or word:match("^#case%f[%W]")
        local p = prev_code_line(view, l)
        if not special and p and (open == nil or p > open.line) and continues(view, p) then
            return base + sw
        end
    end
    return base
end

function _G.StorthIndent()
    return calculate(vim.api.nvim_get_current_buf(), vim.v.lnum)
end

local function setup(buf)
    vim.api.nvim_buf_call(buf, function()
        vim.opt_local.commentstring = "// %s"
        vim.opt_local.comments = "s1:/*,mb:*,ex:*/,:///,://"
        vim.opt_local.shiftwidth = 4
        vim.opt_local.softtabstop = 4
        vim.opt_local.tabstop = 4
        vim.opt_local.expandtab = true
        vim.opt_local.indentexpr = "v:lua.StorthIndent()"
        vim.opt_local.indentkeys = "0{,0},0),0],!^F,o,O,e"
        vim.opt_local.cindent = false
        vim.opt_local.smartindent = false
        vim.opt_local.makeprg = "storthc run %"
        vim.opt_local.errorformat = "%f:%l:%c: %t%*[a-z]: %m"
        vim.opt_local.suffixesadd = ".st"
        vim.keymap.set("n", "<leader>r", "<cmd>write<bar>make<cr>", { buffer = buf, silent = true })
        highlight()
    end)
end

vim.filetype.add({ extension = { st = "storth" } })

vim.api.nvim_create_autocmd("FileType", {
    group = group,
    pattern = "storth",
    callback = function(args)
        setup(args.buf)
    end,
})

for _, buf in ipairs(vim.api.nvim_list_bufs()) do
    if vim.api.nvim_buf_is_loaded(buf) and vim.api.nvim_buf_get_name(buf):match("%.st$") then
        vim.bo[buf].filetype = "storth"
        setup(buf)
    end
end
