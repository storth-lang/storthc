enum Step {
    Yield,
    Blocked,
    Done,
    Failed,
}

struct Report {
    id: i64;
    title: string;
    step: Step;
    resumes: i64;
    progress: i64;
}

trait Resumable($C) {
    self = *$C;
    fn resume(self: *Self) -> Step;
    fn title(self: *Self) -> string;
    fn progress(self: *Self) -> i64;
}

struct Task {
    object: Resumable;
    step: Step;
    resumes: i64;
}

struct Scheduler {
    tasks: [..]Task;
}

impl Scheduler {
    fn spawn(self: *Self, object: *$C, how: Resumable($C)) -> i64 {
        bound := how;
        bound.self = object;
        erased : Resumable = bound;
        id := self.tasks.count;
        array_add(&self.tasks, Task { erased, Step.Yield, 0 });
        return id;
    }

    fn spawn(self: *Self, fiber: *Fiber) -> i64 {
        return self.spawn(fiber, fiber_task);
    }

    fn tick(self: *Self) -> bool {
        moved := false;
        live := false;
        for i: 0..self.tasks.count {
            task := &self.tasks.items[i];
            if task.step == Step.Done || task.step == Step.Failed { continue; }
            object := task.object;
            task.step = object.resume();
            task.resumes += 1;
            if task.step != Step.Blocked { moved = true; }
            if task.step == Step.Yield || task.step == Step.Blocked { live = true; }
        }
        return moved && live;
    }

    fn run(self: *Self) {
        while self.tick() {}
    }

    fn report(self: *Self, id: i64) -> Report {
        task := self.tasks.items[id];
        object := task.object;
        return Report { id, object.title(), task.step, task.resumes, object.progress() };
    }
}

fn for_expansion(sched: *Scheduler, body: #body) {
    round := 0;
    running := true;
    while running {
        running = sched.tick();
        round += 1;
        body(round);
    }
}

struct Fiber_Context {
    rsp: *void;
    rbp: *void;
    rbx: *void;
    r12: *void;
    r13: *void;
    r14: *void;
    r15: *void;
}

enum Fiber_Status {
    Unstarted,
    Ready,
    Running,
    Suspended,
    Finished,
}

trait Body($S) {
    self = *$S;
    fn run(self: *Self, fiber: *Fiber) -> void;
    fn title(self: *Self) -> string;
    fn progress(self: *Self) -> i64;
}

trait Stacks($A) {
    self = *$A;
    fn acquire(self: *Self, size: u64) -> *void;
    fn release(self: *Self, base: *void, size: u64) -> void;
}

struct Fiber {
    ctx: Fiber_Context;
    caller: Fiber_Context;
    status: Fiber_Status;
    base: *void;
    size: u64;
    body: Body;
    stacks: Stacks;
}

struct Mapped_Stacks {
    guard: u64;
}

mapped_stacks := Mapped_Stacks { 4096 };

mapped_stack_source := Stacks(Mapped_Stacks) {
    fn acquire(self: *Self, size: u64) -> *void {
        base := mmap(null, size, 1 | 2, 2 | 32, -1, 0);
        if cast(i64)base == -1 { return null; }
        mprotect(base, self.guard, 0);
        return base;
    }

    fn release(self: *Self, base: *void, size: u64) -> void {
        munmap(base, size);
    }
};

impl Fiber {
    fn start(self: *Self, state: *$S, body: Body($S), size: u64 = 262144) -> bool {
        return self.start_in(state, body, &mapped_stacks, mapped_stack_source, size);
    }

    fn start_in(self: *Self, state: *$S, body: Body($S), memory: *$A, stacks: Stacks($A), size: u64 = 262144) -> bool {
        source := stacks;
        source.self = memory;
        base := source.acquire(size);
        if base == null { return false; }

        bound := body;
        bound.self = state;

        self.body = bound;
        self.stacks = source;
        self.base = base;
        self.size = size;
        self.status = Fiber_Status.Ready;

        entry := fiber_entry;
        entry_ptr := cast(**void)&entry;
        start := fiber_trampoline;
        start_ptr := cast(**void)&start;

        top := (cast(u64)base + size) & ~0xF;
        sp := top - 72;
        *(cast(**void)sp) = *entry_ptr;

        self.ctx.rsp = cast(*void)sp;
        self.ctx.rbp = null;
        self.ctx.rbx = cast(*void)self;
        self.ctx.r12 = *start_ptr;
        self.ctx.r13 = null;
        self.ctx.r14 = null;
        self.ctx.r15 = null;
        return true;
    }

    fn resume(self: *Self) -> bool {
        if self.status != Fiber_Status.Ready && self.status != Fiber_Status.Suspended { return false; }
        self.status = Fiber_Status.Running;
        fiber_switch(&self.caller, &self.ctx);
        return self.status != Fiber_Status.Finished;
    }

    fn suspend(self: *Self) {
        self.status = Fiber_Status.Suspended;
        fiber_switch(&self.ctx, &self.caller);
    }

    fn destroy(self: *Self) {
        if self.base != null {
            stacks := self.stacks;
            stacks.release(self.base, self.size);
            self.base = null;
            self.status = Fiber_Status.Finished;
        }
    }
}

fiber_task := Resumable(Fiber) {
    fn resume(self: *Self) -> Step {
        if self.resume() { return Step.Yield; }
        if self.status == Fiber_Status.Finished { return Step.Done; }
        return Step.Failed;
    }

    fn title(self: *Self) -> string {
        body := self.body;
        return body.title();
    }

    fn progress(self: *Self) -> i64 {
        body := self.body;
        return body.progress();
    }
};

fn for_expansion(fiber: *Fiber, body: #body) {
    resumes := 0;
    while fiber.resume() {
        resumes += 1;
        body(resumes);
    }
}

fn fiber_trampoline(raw: *void) {
    fiber := cast(*Fiber)raw;
    body := fiber.body;
    body.run(fiber);
    fiber.status = Fiber_Status.Finished;
    fiber_switch(&fiber.ctx, &fiber.caller);
}

fn fiber_switch(from: *Fiber_Context, to: *Fiber_Context) {
    #asm {
        mov rsp, rbp
        pop rbp

        mov [rdi + 0x00], rsp
        mov [rdi + 0x08], rbp
        mov [rdi + 0x10], rbx
        mov [rdi + 0x18], r12
        mov [rdi + 0x20], r13
        mov [rdi + 0x28], r14
        mov [rdi + 0x30], r15

        mov rsp, [rsi + 0x00]
        mov rbp, [rsi + 0x08]
        mov rbx, [rsi + 0x10]
        mov r12, [rsi + 0x18]
        mov r13, [rsi + 0x20]
        mov r14, [rsi + 0x28]
        mov r15, [rsi + 0x30]
        ret
    }
}

fn fiber_entry() {
    #asm {
        add rsp, 0x18
        xor rbp, rbp
        push rbp
        mov rdi, rbx
        jmp r12
    }
}

#import "Array";
#import "Core";
#import "Os";
