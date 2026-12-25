union Next {
    Ready($T);
    Pending;
    End;
}

struct Stream {
    items: [..]$T;
    closed: bool;
}

impl Stream {
    fn put(self: *Self, value: $T) {
        array_add(&self.items, value);
    }

    fn peek(self: *Self, index: i64) -> Next($T) {
        if index < self.items.count { return .Ready(self.items.items[index]); }
        if self.closed { return .End; }
        return .Pending;
    }
}

enum Why {
    Axiom,
    Predict,
    Scan,
    Complete,
}

struct Proof {
    why: Why;
    from: i64;
    other: i64;
    node: i64;
    kids: [3]i64;
}

struct Chart {
    items: [..]$I;
    proofs: [..]Proof;
    head: i64;
}

impl Chart {
    fn has(self: *Self, item: $I) -> bool {
        for i: 0..self.items.count {
            if self.items.items[i] == item { return true; }
        }
        return false;
    }

    fn add(self: *Self, item: $I, proof: Proof) {
        if self.has(item) { return; }
        array_add(&self.items, item);
        array_add(&self.proofs, proof);
    }
}

trait Logic($L, $I) {
    fn axioms(l: *$L, chart: *Chart($I)) -> void;
    fn consequences(l: *$L, chart: *Chart($I), trigger: i64) -> Step;
    fn proved(l: *$L, chart: *Chart($I)) -> bool;
}

impl Chart {
    fn step(self: *Self, rules: *$L, logic: Logic($L, $I)) -> Step {
        if self.items.count == 0 {
            logic.axioms(rules, self);
            return Step.Yield;
        }
        if self.head == self.items.count {
            if logic.proved(rules, self) { return Step.Done; }
            return Step.Failed;
        }
        result := logic.consequences(rules, self, self.head);
        if result == Step.Yield { self.head += 1; }
        return result;
    }
}

enum Sym {
    Goal,
    Expr,
    Term,
    Factor,
    Num,
    Plus,
    Star,
    Open,
    Close,
    Bad,
}

fn is_terminal(s: Sym) -> bool {
    return s == Sym.Num || s == Sym.Plus || s == Sym.Star || s == Sym.Open || s == Sym.Close || s == Sym.Bad;
}

fn spelling(s: Sym) -> string {
    if s == Sym.Plus { return "+"; }
    if s == Sym.Star { return "*"; }
    if s == Sym.Open { return "("; }
    if s == Sym.Close { return ")"; }
    if s == Sym.Num { return "num"; }
    if s == Sym.Expr { return "E"; }
    if s == Sym.Term { return "T"; }
    if s == Sym.Factor { return "F"; }
    if s == Sym.Goal { return "S"; }
    return "?";
}

struct Token {
    kind: Sym;
    pos: i64;
    value: i64;
}

trait Source($S) {
    self = *$S;
    fn next(self: *Self) -> Next(Token);
}

struct Lexer {
    text: string;
    pos: i64;
    out: *Stream(Token);
}

fn is_digit(c: char) -> bool {
    return c >= '0' && c <= '9';
}

lexer_source := Source(Lexer) {
    fn next(self: *Self) -> Next(Token) {
        while self.pos < self.text.len && self.text[self.pos] == ' ' { self.pos += 1; }
        if self.pos >= self.text.len { return .End; }

        start := self.pos;
        c := self.text[self.pos];
        self.pos += 1;

        if is_digit(c) {
            value := cast(i64)c - cast(i64)'0';
            while self.pos < self.text.len && is_digit(self.text[self.pos]) {
                value = value * 10 + cast(i64)self.text[self.pos] - cast(i64)'0';
                self.pos += 1;
            }
            return .Ready(Token { Sym.Num, start, value });
        }

        kind := Sym.Bad;
        if c == '+' { kind = Sym.Plus; }
        if c == '*' { kind = Sym.Star; }
        if c == '(' { kind = Sym.Open; }
        if c == ')' { kind = Sym.Close; }
        return .Ready(Token { kind, start, 0 });
    }
};

lexer_task := Resumable(Lexer) {
    fn resume(self: *Self) -> Step {
        next := lexer_source.next(self);
        if next {
            case Ready(token) {
                self.out.put(token);
                return Step.Yield;
            }
            case Pending { return Step.Blocked; }
            case End {
                self.out.closed = true;
                return Step.Done;
            }
        }
    }

    fn title(self: *Self) -> string { return "lexer"; }

    fn progress(self: *Self) -> i64 { return self.pos; }
};

enum Kind {
    Number,
    Add,
    Mul,
}

struct Node {
    kind: Kind;
    value: i64;
    left: i64;
    right: i64;
}

struct Ast {
    nodes: [..]Node;
}

impl Ast {
    fn push(self: *Self, node: Node) -> i64 {
        array_add(&self.nodes, node);
        return self.nodes.count - 1;
    }

    fn show(self: *Self, id: i64) {
        node := self.nodes.items[id];
        if node.kind == Kind.Number {
            print("{}", node.value);
            return;
        }
        print("({} ", node.kind);
        self.show(node.left);
        print(" ");
        self.show(node.right);
        print(")");
    }
}

struct Rule {
    lhs: Sym;
    len: i64;
    rhs: [3]Sym;
}

fn rule(lhs: Sym, len: i64, a: Sym, b: Sym, c: Sym) -> Rule {
    r: Rule;
    r.lhs = lhs;
    r.len = len;
    r.rhs[0] = a;
    r.rhs[1] = b;
    r.rhs[2] = c;
    return r;
}

struct Item {
    rule: i64;
    dot: i64;
    start: i64;
    end: i64;
}

struct Earley {
    rules: [..]Rule;
    tokens: *Stream(Token);
    ast: *Ast;
}

impl Earley {
    fn build(self: *Self, rule: i64, kids: [3]i64) -> i64 {
        if rule == 1 { return self.ast.push(Node { Kind.Add, 0, kids[0], kids[2] }); }
        if rule == 3 { return self.ast.push(Node { Kind.Mul, 0, kids[0], kids[2] }); }
        if rule == 5 { return kids[1]; }
        return kids[0];
    }

    fn advance(self: *Self, chart: *Chart(Item), idx: i64, kid: i64, end: i64, why: Why, other: i64) {
        item := chart.items.items[idx];
        old := chart.proofs.items[idx];
        proof := Proof { why, idx, other, -1, old.kids };
        proof.kids[item.dot] = kid;
        item.dot += 1;
        item.end = end;
        if chart.has(item) { return; }
        if item.dot == self.rules.items[item.rule].len {
            proof.node = self.build(item.rule, proof.kids);
        }
        chart.add(item, proof);
    }

    fn show(self: *Self, chart: *Chart(Item), idx: i64) {
        item := chart.items.items[idx];
        proof := chart.proofs.items[idx];
        rule := self.rules.items[item.rule];
        print("{} [{}, {} ->", idx, item.start, spelling(rule.lhs));
        for i: 0..rule.len {
            if i == item.dot { print(" ."); }
            print(" {}", spelling(rule.rhs[i]));
        }
        if item.dot == rule.len { print(" ."); }
        print(", {}] {}", item.end, proof.why);
        if proof.why != Why.Axiom { print(" from {}", proof.from); }
        if proof.why == Why.Complete { print(" and {}", proof.other); }
        println("");
    }
}

earley := Logic(Earley, Item) {
    fn axioms(l: *Earley, chart: *Chart(Item)) -> void {
        chart.add(Item { 0, 0, 0, 0 }, Proof { Why.Axiom, -1, -1, -1, {} });
    }

    fn consequences(l: *Earley, chart: *Chart(Item), trigger: i64) -> Step {
        item := chart.items.items[trigger];
        rule := l.rules.items[item.rule];

        if item.dot == rule.len {
            node := chart.proofs.items[trigger].node;
            for k: 0..trigger {
                waiting := chart.items.items[k];
                w := l.rules.items[waiting.rule];
                if waiting.dot < w.len && waiting.end == item.start && w.rhs[waiting.dot] == rule.lhs {
                    l.advance(chart, k, node, item.end, Why.Complete, trigger);
                }
            }
            return Step.Yield;
        }

        wanted := rule.rhs[item.dot];

        if is_terminal(wanted) {
            next := l.tokens.peek(item.end);
            if next {
                case Ready(token) {
                    if token.kind == wanted {
                        leaf := cast(i64)-1;
                        if wanted == Sym.Num {
                            leaf = l.ast.push(Node { Kind.Number, token.value, -1, -1 });
                        }
                        l.advance(chart, trigger, leaf, item.end + 1, Why.Scan, -1);
                    }
                    return Step.Yield;
                }
                case Pending { return Step.Blocked; }
                case End { return Step.Yield; }
            }
        }

        for r: 0..l.rules.count {
            if l.rules.items[r].lhs == wanted {
                chart.add(Item { r, 0, item.end, item.end }, Proof { Why.Predict, trigger, -1, -1, {} });
            }
        }
        for k: 0..trigger {
            done := chart.items.items[k];
            d := l.rules.items[done.rule];
            if done.dot == d.len && done.start == item.end && d.lhs == wanted {
                l.advance(chart, trigger, chart.proofs.items[k].node, done.end, Why.Complete, k);
            }
        }
        return Step.Yield;
    }

    fn proved(l: *Earley, chart: *Chart(Item)) -> bool {
        goal := Item { 0, 1, 0, l.tokens.items.count };
        return l.tokens.closed && chart.has(goal);
    }
};

struct Parser {
    rules: Earley;
    chart: Chart(Item);
}

impl Parser {
    fn root(self: *Self) -> i64 {
        goal := Item { 0, 1, 0, self.rules.tokens.items.count };
        for i: 0..self.chart.items.count {
            if self.chart.items.items[i] == goal { return self.chart.proofs.items[i].node; }
        }
        return -1;
    }

    fn furthest(self: *Self) -> i64 {
        best := cast(i64)0;
        for i: 0..self.chart.items.count {
            end := self.chart.items.items[i].end;
            if end > best { best = end; }
        }
        return best;
    }
}

parser_task := Resumable(Parser) {
    fn resume(self: *Self) -> Step {
        return self.chart.step(&self.rules, earley);
    }

    fn title(self: *Self) -> string { return "parser"; }

    fn progress(self: *Self) -> i64 { return self.chart.head; }
};

fn run(text: string) {
    println("input: {}", text);

    tokens := Stream(Token){};
    ast := Ast{};
    lexer := Lexer { text, 0, &tokens };

    parser := Parser{};
    parser.rules.tokens = &tokens;
    parser.rules.ast = &ast;
    array_add(&parser.rules.rules, rule(Sym.Goal, 1, Sym.Expr, Sym.Bad, Sym.Bad));
    array_add(&parser.rules.rules, rule(Sym.Expr, 3, Sym.Expr, Sym.Plus, Sym.Term));
    array_add(&parser.rules.rules, rule(Sym.Expr, 1, Sym.Term, Sym.Bad, Sym.Bad));
    array_add(&parser.rules.rules, rule(Sym.Term, 3, Sym.Term, Sym.Star, Sym.Factor));
    array_add(&parser.rules.rules, rule(Sym.Term, 1, Sym.Factor, Sym.Bad, Sym.Bad));
    array_add(&parser.rules.rules, rule(Sym.Factor, 3, Sym.Open, Sym.Expr, Sym.Close));
    array_add(&parser.rules.rules, rule(Sym.Factor, 1, Sym.Num, Sym.Bad, Sym.Bad));

    sched := Scheduler{};
    parsing := sched.spawn(&parser, parser_task);
    lexing := sched.spawn(&lexer, lexer_task);

    shown := cast(i64)0;
    for round: &sched {
        p := sched.report(parsing);
        l := sched.report(lexing);
        println("round {}: {} {} {}/{} | {} {} {}/{} | tokens {}",
                round, p.title, p.step, p.progress, parser.chart.items.count,
                l.title, l.step, l.progress, text.len, tokens.items.count);

        while shown < parser.chart.items.count {
            print("    ");
            parser.rules.show(&parser.chart, shown);
            shown += 1;
        }
    }

    if sched.report(parsing).step == Step.Done {
        print("ast: ");
        ast.show(parser.root());
        println("");
    } else {
        println("syntax error at token {}", parser.furthest());
    }
}

fn main() -> i32 {
    run("2 + 3 * (4 + 1)");
    run("2 + * 3");
    return 0;
}

#import "Array";
#import "Core";
#import "Coroutines";
