
_SYS_WAIT_H :: 1;
_BITS_SIGNUM_GENERIC_H :: 1;
SIG_ERR :: -1;
SIG_DFL :: 0;
SIG_IGN :: 1;
SIGINT :: 2;
SIGILL :: 4;
SIGABRT :: 6;
SIGFPE :: 8;
SIGSEGV :: 11;
SIGTERM :: 15;
SIGHUP :: 1;
SIGQUIT :: 3;
SIGTRAP :: 5;
SIGKILL :: 9;
SIGPIPE :: 13;
SIGALRM :: 14;
SIGIOT :: 6;
_BITS_SIGNUM_ARCH_H :: 1;
SIGSTKFLT :: 16;
SIGPWR :: 30;
SIGBUS :: 7;
SIGSYS :: 31;
SIGURG :: 23;
SIGSTOP :: 19;
SIGTSTP :: 20;
SIGCONT :: 18;
SIGCHLD :: 17;
SIGTTIN :: 21;
SIGTTOU :: 22;
SIGPOLL :: 29;
SIGXFSZ :: 25;
SIGXCPU :: 24;
SIGVTALRM :: 26;
SIGPROF :: 27;
SIGUSR1 :: 10;
SIGUSR2 :: 12;
SIGWINCH :: 28;
SIGIO :: 29;
SIGCLD :: 17;
_BITS_SIGINFO_ARCH_H :: 1;
_BITS_SIGINFO_CONSTS_H :: 1;
_BITS_SIGEVENT_CONSTS_H :: 1;
_BITS_SIGACTION_H :: 1;
SA_NOCLDSTOP :: 1;
SA_NOCLDWAIT :: 2;
SA_SIGINFO :: 4;
SA_ONSTACK :: 134217728;
SA_RESTART :: 268435456;
SA_NODEFER :: 1073741824;
SA_RESETHAND :: cast(u32) 2147483648;
SA_INTERRUPT :: 536870912;
SA_NOMASK :: 1073741824;
SA_ONESHOT :: cast(u32) 2147483648;
SA_STACK :: 134217728;
SIG_BLOCK :: 0;
SIG_UNBLOCK :: 1;
SIG_SETMASK :: 2;
_BITS_SIGCONTEXT_H :: 1;
FP_XSTATE_MAGIC1 :: 1179670611;
FP_XSTATE_MAGIC2 :: 1179670597;
_SYS_UCONTEXT_H :: 1;
_BITS_SIGSTACK_H :: 1;
MINSIGSTKSZ :: 2048;
SIGSTKSZ :: 8192;
_BITS_SS_FLAGS_H :: 1;
_BITS_SIGTHREAD_H :: 1;
WNOHANG :: 1;
WUNTRACED :: 2;
WSTOPPED :: 2;
WEXITED :: 4;
WCONTINUED :: 8;
WNOWAIT :: 16777216;
WAIT_ANY :: -1;
WAIT_MYPGRP :: 0;
SI_ASYNCNL :: -60;
SI_DETHREAD :: -7;
SI_TKILL :: -6;
SI_SIGIO :: -5;
SI_ASYNCIO :: -4;
SI_MESGQ :: -3;
SI_TIMER :: -2;
SI_QUEUE :: -1;
SI_USER :: 0;
SI_KERNEL :: 128;
ILL_ILLOPC :: 1;
ILL_ILLOPN :: 2;
ILL_ILLADR :: 3;
ILL_ILLTRP :: 4;
ILL_PRVOPC :: 5;
ILL_PRVREG :: 6;
ILL_COPROC :: 7;
ILL_BADSTK :: 8;
ILL_BADIADDR :: 9;
FPE_INTDIV :: 1;
FPE_INTOVF :: 2;
FPE_FLTDIV :: 3;
FPE_FLTOVF :: 4;
FPE_FLTUND :: 5;
FPE_FLTRES :: 6;
FPE_FLTINV :: 7;
FPE_FLT:: 8;
FPE_FLTUNK :: 14;
FPE_CONDTRAP :: 15;
SEGV_MAPERR :: 1;
SEGV_ACCERR :: 2;
SEGV_BNDERR :: 3;
SEGV_PKUERR :: 4;
SEGV_ACCADI :: 5;
SEGV_ADIDERR :: 6;
SEGV_ADIPERR :: 7;
SEGV_MTEAERR :: 8;
SEGV_MTESERR :: 9;
SEGV_CPERR :: 10;
BUS_ADRALN :: 1;
BUS_ADRERR :: 2;
BUS_OBJERR :: 3;
BUS_MCEERR_AR :: 4;
BUS_MCEERR_AO :: 5;
CLD_EXITED :: 1;
CLD_KILLED :: 2;
CLD_DUMPED :: 3;
CLD_TRAPPED :: 4;
CLD_STOPPED :: 5;
CLD_CONTINUED :: 6;
POLL_IN :: 1;
POLL_OUT :: 2;
POLL_MSG :: 3;
POLL_ERR :: 4;
POLL_PRI :: 5;
POLL_HUP :: 6;
SIGEV_SIGNAL :: 0;
SIGEV_NONE :: 1;
SIGEV_THREAD :: 2;
SIGEV_THREAD_ID :: 4;
SS_ONSTACK :: 1;
SS_DISABLE :: 2;

using rusage *void;
struct sigval #union {
    sival_int: i32;
    sival_ptr: *void;
}

enum idtype_t {
    ALL := 0,
    PID := 1,
    PGID := 2,
    PIDFD := 3,
}

struct __sigset_t {
    __val: [16]u64;
}

struct timespec {
    tv_sec: i64;
    tv_nsec: i64;
}

struct siginfo_t {
    si_signo: i32;
    si_errno: i32;
    si_code: i32;
    __pad0: i32;
    _sifields: struct #union {
        _pad: [28]i32;
        _kill: struct {
            si_pid: i32;
            si_uid: u32;
        }
        _timer: struct {
            si_tid: i32;
            si_overrun: i32;
            si_sigval: __sigval_t;
        }
        _rt: struct {
            si_pid: i32;
            si_uid: u32;
            si_sigval: __sigval_t;
        }
        _sigchld: struct {
            si_pid: i32;
            si_uid: u32;
            si_status: i32;
            si_utime: i64;
            si_stime: i64;
        }
        _sigfault: struct {
            si_addr: *void;
            si_addr_lsb: i16;
            _bounds: struct #union {
                _addr_bnd: struct {
                    _lower: *void;
                    _upper: *void;
                }
                _pkey: u32;
            }
        }
        _sigpoll: struct {
            si_band: i64;
            si_fd: i32;
        }
        _sigsys: struct {
            _call_addr: *void;
            _syscall: i32;
            _arch: u32;
        }
    }
}

struct sigstack {
    ss_sp: *void;
    ss_onstack: i32;
}

struct stack_t {
    ss_sp: *void;
    ss_flags: i32;
    ss_size: u64;
}

using __sighandler_t *fn(a0: i32) -> void;

extern fn __sysv_signal(__sig: i32, __handler: *fn(a0: i32) -> void) -> *fn(a0: i32) -> void;

extern fn signal(__sig: i32, __handler: *fn(a0: i32) -> void) -> *fn(a0: i32) -> void;

extern fn kill(__pid: i32, __sig: i32) -> i32;

extern fn killpg(__pgrp: i32, __sig: i32) -> i32;

extern fn raise(__sig: i32) -> i32;

extern fn ssignal(__sig: i32, __handler: *fn(a0: i32) -> void) -> *fn(a0: i32) -> void;

extern fn gsignal(__sig: i32) -> i32;

extern fn psignal(__sig: i32, __s: *char) -> void;

extern fn psiginfo(__pinfo: *siginfo_t, __s: *char) -> void;

extern fn sigblock(__mask: i32) -> i32;

extern fn sigsetmask(__mask: i32) -> i32;

extern fn siggetmask() -> i32;

using sig_t *fn(a0: i32) -> void;

extern fn sigemptyset(__set: *sigset_t) -> i32;

extern fn sigfillset(__set: *sigset_t) -> i32;

extern fn sigaddset(__set: *sigset_t, __signo: i32) -> i32;

extern fn sigdelset(__set: *sigset_t, __signo: i32) -> i32;

extern fn sigismember(__set: *sigset_t, __signo: i32) -> i32;

struct sigaction {
    __sigaction_handler: struct #union {
        sa_handler: *fn(a0: i32) -> void;
        sa_sigaction: *fn(a0: i32, a1: *siginfo_t, a2: *void) -> void;
    }
    sa_mask: __sigset_t;
    sa_flags: i32;
    sa_restorer: *fn() -> void;
}

extern fn sigprocmask(__how: i32, __set: *sigset_t, __oset: *sigset_t) -> i32;

extern fn sigsuspend(__set: *sigset_t) -> i32;

extern fn sigaction(__sig: i32, __act: *sigaction, __oact: *sigaction) -> i32;

extern fn sigpending(__set: *sigset_t) -> i32;

extern fn sigwait(__set: *sigset_t, __sig: *i32) -> i32;

extern fn sigwaitinfo(__set: *sigset_t, __info: *siginfo_t) -> i32;

extern fn sigtimedwait(__set: *sigset_t, __info: *siginfo_t, __timeout: *timespec) -> i32;

extern fn sigqueue(__pid: i32, __sig: i32, __val: sigval) -> i32;

struct _fpx_sw_bytes {
    magic1: u32;
    extended_size: u32;
    xstate_bv: u64;
    xstate_size: u32;
    __glibc_reserved1: [7]u32;
}

struct _fpreg {
    significand: [4]u16;
    exponent: u16;
}

struct _fpxreg {
    significand: [4]u16;
    exponent: u16;
    __glibc_reserved1: [3]u16;
}

struct _xmmreg {
    element: [4]u32;
}

struct _fpstate {
    cwd: u16;
    swd: u16;
    ftw: u16;
    fop: u16;
    rip: u64;
    rdp: u64;
    mxcsr: u32;
    mxcr_mask: u32;
    _st: [8]_fpxreg;
    _xmm: [16]_xmmreg;
    __glibc_reserved1: [24]u32;
}

struct sigcontext {
    r8: u64;
    r9: u64;
    r10: u64;
    r11: u64;
    r12: u64;
    r13: u64;
    r14: u64;
    r15: u64;
    rdi: u64;
    rsi: u64;
    rbp: u64;
    rbx: u64;
    rdx: u64;
    rax: u64;
    rcx: u64;
    rsp: u64;
    rip: u64;
    eflags: u64;
    cs: u16;
    gs: u16;
    fs: u16;
    __pad0: u16;
    err: u64;
    trapno: u64;
    oldmask: u64;
    cr2: u64;
    _anon0: struct #union {
        fpstate: *_fpstate;
        __fpstate_word: u64;
    }
    __reserved1: [8]u64;
}

struct _xsave_hdr {
    xstate_bv: u64;
    __glibc_reserved1: [2]u64;
    __glibc_reserved2: [5]u64;
}

struct _ymmh_state {
    ymmh_space: [64]u32;
}

struct _xstate {
    fpstate: _fpstate;
    xstate_hdr: _xsave_hdr;
    ymmh: _ymmh_state;
}

extern fn sigreturn(__scp: *sigcontext) -> i32;

struct _libc_fpxreg {
    significand: [4]u16;
    exponent: u16;
    __glibc_reserved1: [3]u16;
}

struct _libc_xmmreg {
    element: [4]u32;
}

struct _libc_fpstate {
    cwd: u16;
    swd: u16;
    ftw: u16;
    fop: u16;
    rip: u64;
    rdp: u64;
    mxcsr: u32;
    mxcr_mask: u32;
    _st: [8]_libc_fpxreg;
    _xmm: [16]_libc_xmmreg;
    __glibc_reserved1: [24]u32;
}

using fpregset_t *_libc_fpstate;

struct mcontext_t {
    gregs: [23]i64;
    fpregs: *_libc_fpstate;
    __reserved1: [8]u64;
}

struct ucontext_t {
    uc_flags: u64;
    uc_link: *ucontext_t;
    uc_stack: stack_t;
    uc_mcontext: mcontext_t;
    uc_sigmask: sigset_t;
    __fpregs_mem: _libc_fpstate;
    __ssp: [4]u64;
}

extern fn siginterrupt(__sig: i32, __interrupt: i32) -> i32;

extern fn sigaltstack(__ss: *stack_t, __oss: *stack_t) -> i32;

extern fn sigstack(__ss: *sigstack, __oss: *sigstack) -> i32;

struct __atomic_wide_counter #union {
    __value64: u64;
    __value32: struct {
        __low: u32;
        __high: u32;
    }
}

extern fn pthread_sigmask(__how: i32, __newmask: *__sigset_t, __oldmask: *__sigset_t) -> i32;

extern fn pthread_kill(__threadid: u64, __signo: i32) -> i32;

extern fn __libc_current_sigrtmin() -> i32;

extern fn __libc_current_sigrtmax() -> i32;

extern fn wait(__stat_loc: *i32) -> i32;

extern fn waitpid(__pid: i32, __stat_loc: *i32, __options: i32) -> i32;

extern fn waitid(__idtype: idtype_t, __id: u32, __infop: *siginfo_t, __options: i32) -> i32;

extern fn wait3(__stat_loc: *i32, __options: i32, __usage: *rusage) -> i32;

extern fn wait4(__pid: i32, __stat_loc: *i32, __options: i32, __usage: *rusage) -> i32;

