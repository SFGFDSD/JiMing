/* Single-kernel-stack preemptive scheduler. Interrupts arrive only while
 * executing user code or in the idle loop. Blocking syscalls are continuations
 * of saved user register frames, not sleepers on private kernel stacks. */
#include "k.h"
#include <sys/syscall.h>
#include <sched.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <sys/time.h>
#include <sys/sysinfo.h>
#include <sys/times.h>
#include <ucontext.h>
Task tasks[NTASK], *cur;
Proc procs[NPROC], *proc;
u64 change;
static int nextid = 1, high, rot;
static u64 last, quantum, polled, boot;
static void *fault_env[5];
static bool handling;

static Proc *new_proc(void) {
    for (int i = 0; i < NPROC; i++)
        if (!procs[i].pid) {
            Proc *p = procs + i;
            memset(p, 0, offsetof(Proc, area));
            p->uid = 1000;
            return p;
        }
    return NULL;
}

static Task *new_task(void) {
    for (int i = 0; i < NTASK; i++)
        if (!tasks[i].state) {
            Task *t = tasks + i;
            memset(t, 0, sizeof(*t));
            t->tid = nextid++;
            t->state = READY;
            high = MAX(high, i + 1);
            info.tasks++;
            return t;
        }
    return NULL;
}

static void activate(Task *t) {
    cur = t;
    if (t->proc != proc) {
        proc = t->proc;
        as_set(proc->cr3);
    }
}

long block(int type, u64 deadline) {
    cur->state = type;
    cur->watch = change;
    if (!cur->deadline)
        cur->deadline = deadline;
    return WAITING;
}

void wake(Task *t, long result) {
    t->state = READY;
    t->r.ax = result;
    t->deadline = 0;
    t->addr = 0;
}

static void reap(void) {
    for (int i = 0; i < NPROC; i++) {
        Proc *p = procs + i;
        if (p->dead && !p->nthreads && p->cr3) {
            if (p == proc) {
                as_set(0x10000);
                proc = NULL;
            }
            as_destroy(p);
            if (p->ppid == 1 && p->pid != 1 && procs[0].act[SIGCHLD].fn == 1)
                p->pid = 0;
        }
    }
}

int futex_wake(u64 addr, int count, u32 mask) {
    int n = 0;
    for (int i = 0; i < high && n < count; i++) {
        Task *t = tasks + i;
        if (t->state == FUTEX_WAIT && t->proc == proc && t->addr == addr && (t->bitset & mask)) {
            wake(t, 0);
            n++;
        }
    }
    return n;
}

static void die(Task *t) {
    if (!t->state)
        return;
    if (t->cleartid && ULIM(t->cleartid, 4) && area_lookup(t->cleartid)) {
        *(int *)t->cleartid = 0;
        futex_wake(t->cleartid, 1, ~0u);
    }
    t->state = UNUSED;
    t->proc->nthreads--;
    info.tasks--;
}

void exit_task(int status, int group) {
    if (group) {
        for (int i = 0; i < high; i++)
            if (tasks[i].state && tasks[i].proc == proc)
                die(tasks + i);
    } else
        die(cur);
    if (proc->nthreads)
        return;
    logk("exit[%d] %s status=%x rss=%lu pages\n", proc->pid, cur->name, status, proc->rss);
    for (int i = 0; i < NFD; i++)
        if (fd(i))
            fdclose(proc, i);
    proc->status = status;
    proc->dead = true;
    for (int i = 0; i < high; i++) {
        Task *t = tasks + i;
        if (t->state == VFORK_WAIT && t->vchild == proc->pid)
            wake(t, proc->pid);
    }
    for (int i = 0; i < NPROC; i++)
        if (procs[i].pid && procs[i].ppid == proc->pid)
            procs[i].ppid = 1;
    if (proc->ppid)
        signal_send(proc->ppid, SIGCHLD);
    notify();
}

static long do_clone(u64 flags, u64 sp, u64 ptid, u64 ctid, u64 tls) {
    Task *t = new_task();
    if (!t)
        return -EAGAIN;
    int id = t->tid;
    *t = *cur;
    t->tid = id;
    t->state = READY;
    t->r.ax = 0;
    t->deadline = t->pending = t->robust = t->cleartid = t->cpu = 0;
    if (sp)
        t->r.sp = sp;
    if (flags & CLONE_SETTLS)
        t->fs = tls;
    if (flags & CLONE_THREAD) {
        proc->nthreads++;
        t->alt = (stack_t){.ss_flags = SS_DISABLE};
    } else {
        Proc *p = new_proc();
        if (!p) {
            t->state = 0;
            info.tasks--;
            return -EAGAIN;
        }
        memcpy(p, proc, offsetof(Proc, area));
        p->pid = id;
        p->ppid = proc->pid;
        p->nthreads = 1;
        p->init = false;
        p->cpu = 0;
        t->proc = p;
        as_copy(p, proc);
        for (int i = 0; i < NFD; i++)
            if (fd(i))
                fd(i)->refs++;
    }
    if (flags & CLONE_CHILD_CLEARTID)
        t->cleartid = ctid;
    if ((flags & CLONE_PARENT_SETTID) && ptid)
        *(int *)ptid = id;
    if ((flags & CLONE_PIDFD) && ptid) {
        File *f = file_new(PIDFD, O_RDONLY);
        if (f)
            f->off = id;
        *(int *)ptid = install(f, 1);
    }
    if ((flags & CLONE_CHILD_SETTID) && ctid) {
        Task *s = cur;
        activate(t);
        *(int *)ctid = id;
        activate(s);
    }
    TRACE("clone %d -> %d (%lx)\n", cur->tid, id, flags);
    if (flags & CLONE_VFORK) {
        cur->vchild = id;
        return block(VFORK_WAIT, 0);
    }
    return id;
}

static long wait_child(int pid, int *status, int flags, siginfo_t *si) {
    int any = 0;
    for (int i = 0; i < NPROC; i++) {
        Proc *p = procs + i;
        if (!p->pid || p->ppid != proc->pid || (pid > 0 && p->pid != pid))
            continue;
        any = 1;
        if (!p->dead)
            continue;
        int id = p->pid;
        if (status)
            *status = p->status;
        if (si) {
            memset(si, 0, sizeof(*si));
            si->si_signo = SIGCHLD;
            si->si_pid = id;
            si->si_code = CLD_EXITED;
            si->si_status = p->status >> 8;
        }
        if (!(flags & WNOWAIT)) {
            if (p->cr3)
                as_destroy(p);
            p->pid = 0;
        }
        return si ? 0 : id;
    }
    if (!any)
        return -ECHILD;
    if (flags & WNOHANG) {
        if (si)
            memset(si, 0, sizeof(*si));
        return 0;
    }
    return block(IO_WAIT, 0);
}

static long futex(u64 addr, int op, u32 val, u64 timeout, u64 other, u32 bits) {
    if (addr % 4 || !ULIM(addr, 4))
        return -EINVAL;
    int cmd = op & 127;
    switch (cmd) {
        case 0:
        case 9: {
            if (*(volatile u32 *)addr != val)
                return -EAGAIN;
            u64 end = 0;
            if (timeout) {
                u64 n = ns((void *)timeout);
                if (cmd == 0)
                    end = now() + n;
                else {
                    u64 base = (op & 256) ? wall() : now();
                    if (n <= base)
                        return -ETIMEDOUT;
                    end = now() + (n - base);
                }
            }
            cur->addr = addr;
            cur->bitset = cmd == 9 ? bits : ~0u;
            return block(FUTEX_WAIT, end);
        }
        case 1:
        case 10:
            return futex_wake(addr, val, cmd == 10 ? bits : ~0u);
        case 3:
        case 4: {
            if (cmd == 4 && *(u32 *)addr != bits)
                return -EAGAIN;
            int n = futex_wake(addr, val, ~0u);
            for (int i = 0; i < high && timeout; i++) {
                Task *t = tasks + i;
                if (t->state == FUTEX_WAIT && t->proc == proc && t->addr == addr) {
                    t->addr = other;
                    n++;
                    timeout--;
                }
            }
            return n;
        }
        case 5:
            return futex_wake(addr, val, ~0u) + futex_wake(other, timeout, ~0u);
        default:
            return -ENOSYS;
    }
}

static u64 sigbit(int sig) {
    return 1ul << (sig - 1);
}

long signal_send(int tid, int sig) {
    if (sig < 0 || sig > 64)
        return -EINVAL;
    for (int i = 0; i < high; i++) {
        Task *t = tasks + i;
        if (!t->state || t->tid != tid)
            continue;
        if (!sig)
            return 0;
        u64 fn = t->proc->act[sig].fn;
        if (fn == 1 || (!fn && (sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT)))
            return 0;
        t->pending |= sigbit(sig);
        if (!(t->mask & sigbit(sig)) && t->state != READY && t->state != VFORK_WAIT)
            wake(t, -EINTR);
        return 0;
    }
    return -ESRCH;
}

static void save_context(ucontext_t *u, Frame *r) {
    greg_t *g = u->uc_mcontext.gregs;
    g[REG_R8] = r->r8;
    g[REG_R9] = r->r9;
    g[REG_R10] = r->r10;
    g[REG_R11] = r->r11;
    g[REG_R12] = r->r12;
    g[REG_R13] = r->r13;
    g[REG_R14] = r->r14;
    g[REG_R15] = r->r15;
    g[REG_RDI] = r->di;
    g[REG_RSI] = r->si;
    g[REG_RBP] = r->bp;
    g[REG_RBX] = r->bx;
    g[REG_RDX] = r->dx;
    g[REG_RAX] = r->ax;
    g[REG_RCX] = r->cx;
    g[REG_RSP] = r->sp;
    g[REG_RIP] = r->ip;
    g[REG_EFL] = r->flags;
    g[REG_CSGSFS] = 0x001b000000000023ul;
    g[REG_ERR] = r->err;
    g[REG_TRAPNO] = r->vec;
    g[REG_CR2] = cur->trapaddr;
}

static long restore_user(void) {
    Frame *r = &cur->r;
    ucontext_t *u = (void *)r->sp;
    greg_t *g = u->uc_mcontext.gregs;
    r->r8 = g[REG_R8];
    r->r9 = g[REG_R9];
    r->r10 = g[REG_R10];
    r->r11 = g[REG_R11];
    r->r12 = g[REG_R12];
    r->r13 = g[REG_R13];
    r->r14 = g[REG_R14];
    r->r15 = g[REG_R15];
    r->di = g[REG_RDI];
    r->si = g[REG_RSI];
    r->bp = g[REG_RBP];
    r->bx = g[REG_RBX];
    r->dx = g[REG_RDX];
    r->ax = g[REG_RAX];
    r->cx = g[REG_RCX];
    r->sp = g[REG_RSP];
    r->ip = g[REG_RIP];
    r->flags = (g[REG_EFL] & 0xcd5) | 0x202;
    memcpy(&cur->mask, &u->uc_sigmask, 8);
    if (u->uc_mcontext.fpregs) {
        memcpy(cur->fx, u->uc_mcontext.fpregs, 512);
        *(u32 *)(cur->fx + 24) &= 0xffbf;
        if (has_avx) {
            memcpy(cur->fx + 576, (void *)u->uc_mcontext.fpregs + 576, 256);
            *(u64 *)(cur->fx + 512) = 7;
        }
    }
    return RESTORED;
}

static void deliver(void) {
    u64 pending = cur->pending & ~cur->mask;
    int sig = cur->trapsig ? cur->trapsig : pending ? __builtin_ctzl(pending) + 1 : 0;
    if (!sig)
        return;
    cur->pending &= ~sigbit(sig);
    SigAct a = proc->act[sig];
    int code = cur->trapsig ? cur->code : -6;
    cur->trapsig = 0;
    if (a.fn == 1 && sig != SIGKILL)
        return;
    if (!a.fn || sig == SIGKILL) {
        logk("fatal signal %d tid=%d %s\n", sig, cur->tid, cur->name);
        dump_regs(&cur->r);
        exit_task(sig, 1);
        return;
    }
    Frame *r = &cur->r;
    u64 top = r->sp - 128;
    stack_t ss = cur->alt;
    if ((a.flags & SA_ONSTACK) && ss.ss_sp && !(ss.ss_flags & SS_DISABLE) &&
        (r->sp < (u64)ss.ss_sp || r->sp >= (u64)ss.ss_sp + ss.ss_size))
        top = (u64)ss.ss_sp + ss.ss_size;
    u64 fx = (top - sizeof(cur->fx)) & ~63ul, sp = ((fx - 448) & ~15ul) - 8;
    if (!area_lookup(sp)) {
        exit_task(SIGSEGV, 1);
        return;
    }
    *(u64 *)sp = a.rest;
    ucontext_t *u = (void *)(sp + 8);
    memset(u, 0, 440);
    u->uc_stack = ss;
    memcpy(&u->uc_sigmask, &cur->mask, 8);
    save_context(u, r);
    u->uc_mcontext.fpregs = (void *)fx;
    memcpy((void *)fx, cur->fx, sizeof(cur->fx));
    siginfo_t *si = (void *)(sp + 8 + 304);
    si->si_signo = sig;
    si->si_code = code;
    if (code > 0)
        si->si_addr = (void *)cur->trapaddr;
    else
        si->si_pid = proc->pid;
    cur->mask |= a.mask;
    if (!(a.flags & SA_NODEFER))
        cur->mask |= sigbit(sig);
    if (a.flags & SA_RESETHAND)
        proc->act[sig].fn = 0;
    r->sp = sp;
    r->ip = a.fn;
    r->di = sig;
    r->si = (u64)si;
    r->dx = (u64)u;
    r->ax = 0;
    r->flags = 0x202;
}

void dump_regs(Frame *r) {
    logk("vec=%lu error=%lx ip=%lx sp=%lx addr=%lx ax=%lx bx=%lx cx=%lx dx=%lx di=%lx si=%lx bp=%lx "
         "tid=%d\n",
         r->vec, r->err, r->ip, r->sp, cr2(), r->ax, r->bx, r->cx, r->dx, r->di, r->si, r->bp,
         cur ? cur->tid : 0);
    if (proc && proc->cr3) {
        Area *a = area_lookup(r->ip);
        if (a && a->node)
            logk("  %s + %lx\n", a->node->name, r->ip - a->start + a->off);
    }
}

static long limit(int res, struct rlimit *r) {
    if (r) {
        r->rlim_cur = r->rlim_max = RLIM_INFINITY;
        if (res == RLIMIT_STACK)
            r->rlim_cur = 16 * 1024 * 1024;
        if (res == RLIMIT_NOFILE)
            r->rlim_cur = r->rlim_max = NFD;
        if (res == RLIMIT_CORE)
            r->rlim_cur = 0;
        if (res == RLIMIT_NPROC)
            r->rlim_cur = r->rlim_max = NTASK;
    }
    return 0;
}

long abi_call(int nr, u64 a, u64 b, u64 c, u64 d, u64 e, u64 g) {
    switch (nr) {
        case SYS_arch_prctl:
            switch (a) {
                case 0x1001:
                case 0x1002:
                    if (b >= USEREND)
                        return -EPERM;
                    if (a == 0x1001)
                        cur->gs = b;
                    else
                        cur->fs = b;
                    return 0;
                case 0x1003:
                case 0x1004:
                    *(u64 *)b = a == 0x1003 ? cur->fs : cur->gs;
                    return 0;
                default:
                    return -EINVAL;
            }
        case SYS_set_tid_address:
            cur->cleartid = a;
            return cur->tid;
        case SYS_set_robust_list:
            cur->robust = a;
            return 0;
        case SYS_getpid:
            return proc->pid;
        case SYS_gettid:
            return cur->tid;
        case SYS_getppid:
            return proc->ppid;
        case SYS_getuid:
        case SYS_geteuid:
        case SYS_getgid:
        case SYS_getegid:
            return 1000;
        case SYS_getresuid:
        case SYS_getresgid:
            *(int *)a = *(int *)b = *(int *)c = 1000;
            return 0;
        case SYS_getgroups:
            if (a)
                *(int *)b = 1000;
            return 1;
        case SYS_getpgrp:
        case SYS_getpgid:
        case SYS_getsid:
            return 1;
        case SYS_sched_setattr:
        case SYS_setpgid:
        case SYS_setsid:
        case SYS_setpriority:
        case SYS_sched_setaffinity:
            return 0;
        case SYS_getpriority:
            return 20;
        case SYS_sched_getaffinity:
            if (b < 8)
                return -EINVAL;
            *(u64 *)c = 1;
            return 8;
        case SYS_sched_getscheduler:
            return 0;
        case SYS_sched_getparam:
            *(int *)b = 0;
            return 0;
        case SYS_sched_yield:
            quantum = 0;
            return 0;
        case SYS_getcpu:
            if (a)
                *(unsigned *)a = 0;
            if (b)
                *(unsigned *)b = 0;
            return 0;
        case SYS_prctl:
            switch (a) {
                case 15:
                    strcp(cur->name, (void *)b, 16);
                    return 0;
                case 16:
                    strcp((void *)b, cur->name, 16);
                    return 0;
                case 1:
                case 4:
                case 38:
                case 0x53564d41:
                    return 0;
                case 3:
                    return 1;
                default:
                    return -EINVAL;
            }
        case SYS_umask:
            return 022;
        case SYS_getrlimit:
            return limit(a, (void *)b);
        case SYS_setrlimit:
            return 0;
        case SYS_prlimit64:
            return limit(b, (void *)d);
        case SYS_getrusage: {
            struct rusage *u = (void *)b;
            memset(u, 0, sizeof(*u));
            u->ru_maxrss = proc->rss * 4;
            u->ru_utime.tv_sec = proc->cpu / NS;
            u->ru_utime.tv_usec = proc->cpu % NS / 1000;
            return 0;
        }
        case SYS_times:
            if (a) {
                struct tms *t = (void *)a;
                memset(t, 0, sizeof(*t));
                t->tms_utime = proc->cpu / (10 * MS);
            }
            return now() / (10 * MS);
        case SYS_uname: {
            struct utsname *u = (void *)a;
            memset(u, 0, sizeof(*u));
            strcp(u->sysname, "JiMing", 65);
            strcp(u->release, "6.1-abi", 65);
            strcp(u->version, "JiMing / First Light", 65);
            strcp(u->nodename, "sky", 65);
            strcp(u->machine, "x86_64", 65);
            return 0;
        }
        case SYS_sysinfo: {
            struct sysinfo *t = (void *)a;
            memset(t, 0, sizeof(*t));
            t->totalram = info.ram_mib * 1024ul * 1024;
            t->freeram = (info.ram_mib - info.used_mib) * 1024ul * 1024;
            t->mem_unit = 1;
            t->procs = info.tasks;
            t->uptime = now() / NS;
            return 0;
        }
        case SYS_getrandom:
            for (u64 i = 0; i < b; i += 8) {
                u64 x = random64();
                memcpy((void *)a + i, &x, MIN(8ul, b - i));
            }
            return b;
        case SYS_mmap: {
            Node *n = NULL;
            if (!(d & MAP_ANONYMOUS)) {
                File *f = fd(e);
                if (!f || !f->node)
                    return -EBADF;
                n = f->node;
            }
            return vm_map(a, b, c, d, n, g);
        }
        case SYS_mprotect:
            return vm_protect(a, b, c);
        case SYS_munmap:
            return vm_unmap(a, b);
        case SYS_mremap:
            return vm_remap(a, b, c, d, e);
        case SYS_madvise:
            if (c == MADV_DONTNEED)
                return vm_clear(a, b);
            return 0;
        case SYS_msync:
        case SYS_mlock:
        case SYS_munlock:
        case SYS_membarrier:
            return 0;
        case SYS_mincore:
            memset((void *)c, 1, UP(b) / PAGE);
            return 0;
        case SYS_brk:
            if (a >= proc->basebrk && a - proc->basebrk <= 1ul << 30) {
                u64 lo = UP(proc->brk), hi = UP(a);
                if (hi > lo && vm_map(lo, hi - lo, 3, MAP_ANONYMOUS | MAP_PRIVATE | MAP_FIXED_NOREPLACE,
                                      NULL, 0) < 0)
                    return proc->brk;
                if (hi < lo)
                    vm_unmap(hi, lo - hi);
                proc->brk = a;
            }
            return proc->brk;
        case SYS_clock_gettime:
            tots(clk(a), (void *)b);
            return 0;
        case SYS_clock_getres:
            if (b)
                tots(1, (void *)b);
            return 0;
        case SYS_gettimeofday:
            if (a) {
                u64 n = wall();
                *(struct timeval *)a = (struct timeval){n / NS, n % NS / 1000};
            }
            if (b)
                *(u64 *)b = 0;
            return 0;
        case SYS_time: {
            long t = wall() / NS;
            if (a)
                *(long *)a = t;
            return t;
        }
        case SYS_nanosleep:
            c = a;
            b = 0;
            a = 1; /* fall through */
        case SYS_clock_nanosleep: {
            u64 duration = ns((void *)c);
            if (b & 1) {
                u64 x = clk(a);
                if (x >= duration)
                    return 0;
                duration -= x;
            }
            return duration ? block(SLEEP_WAIT, now() + duration) : 0;
        }
        case SYS_futex:
            return futex(a, b, c, d, e, g);
        case SYS_clone:
            return do_clone(a, b, c, d, e);
        case SYS_fork:
        case SYS_vfork:
            return do_clone(nr == SYS_vfork ? CLONE_VFORK | SIGCHLD : SIGCHLD, 0, 0, 0, 0);
        case SYS_execve:
            return exec((void *)a, (void *)b, (void *)c);
        case SYS_exit:
        case SYS_exit_group:
            exit_task((a & 255) << 8, nr == SYS_exit_group);
            return WAITING;
        case SYS_wait4:
            if (d)
                memset((void *)d, 0, sizeof(struct rusage));
            return wait_child(a, (void *)b, c, NULL);
        case SYS_waitid:
            if (a == 3) {
                File *f = fd(b);
                if (!f)
                    return -EBADF;
                b = f->off;
            }
            return wait_child(a ? (int)b : -1, NULL, d, (void *)c);
        case SYS_rt_sigaction:
            if (a < 1 || a > 64 || a == 9 || a == 19)
                return -EINVAL;
            if (c)
                memcpy((void *)c, proc->act + a, sizeof(SigAct));
            if (b)
                memcpy(proc->act + a, (void *)b, sizeof(SigAct));
            return 0;
        case SYS_rt_sigprocmask: {
            u64 mask = b ? *(u64 *)b : 0;
            if (c)
                *(u64 *)c = cur->mask;
            if (b) {
                if (a == 0)
                    cur->mask |= mask;
                else if (a == 1)
                    cur->mask &= ~mask;
                else
                    cur->mask = mask;
                cur->mask &= ~(sigbit(9) | sigbit(19));
            }
            return 0;
        }
        case SYS_rt_sigpending:
            *(u64 *)a = cur->pending;
            return 0;
        case SYS_sigaltstack:
            if (b)
                memcpy((void *)b, &cur->alt, 24);
            if (a)
                memcpy(&cur->alt, (void *)a, 24);
            return 0;
        case SYS_rt_sigsuspend:
            cur->mask = *(u64 *)a;
            return cur->pending & ~cur->mask ? -EINTR : block(SLEEP_WAIT, 0);
        case SYS_rt_sigreturn:
            return restore_user();
        case SYS_kill:
        case SYS_tkill:
            return signal_send(a ? (int)a : cur->tid, b);
        case SYS_tgkill:
        case SYS_rt_tgsigqueueinfo:
            return signal_send(b, c);
        case SYS_alarm:
        case SYS_setitimer:
            return 0;
        case SYS_pause:
            return block(SLEEP_WAIT, 0);
        default:
            return -ENOSYS;
    }
}

long dispatch_syscall(Frame *r) {
    int nr = r->ax;
    u64 a = r->di, b = r->si, c = r->dx, d = r->r10, e = r->r8, g = r->r9;
    long rc;
    if ((nr == SYS_read || nr == SYS_write || nr == SYS_pread64 || nr == SYS_pwrite64) && c &&
        !ULIM(b, c))
        return -EFAULT;
    rc = abi_call(nr, a, b, c, d, e, g);
    if (rc == -ENOSYS)
        rc = vfs_call(nr, a, b, c, d, e, g);
    if (rc == -ENOSYS)
        rc = async_call(nr, a, b, c, d, e, g);
    if (trace_on == 2 && (nr == SYS_socket || nr == SYS_connect || nr == SYS_bind || nr == SYS_sendto ||
                          nr == SYS_recvfrom || nr == SYS_sendmmsg ||
                          (nr == SYS_recvmsg && fd(a) && fd(a)->kind == INET)))
        logk("net[%d/%d] %d(%lx %lx %lx)=%ld\n", proc->pid, cur->tid, nr, a, b, c, rc);
    if (trace_on >= 3 || (trace_on && rc == -ENOSYS && nr != SYS_clone3 && nr != SYS_rseq))
        logk("[%d] %d(%lx %lx %lx %lx %lx %lx) = %ld\n", cur->tid, nr, a, b, c, d, e, g, rc);
    return rc;
}

static void run_call(void) {
    Frame *r = &cur->r;
    cur->lastcall = r->ax;
    long rc;
    if (__builtin_setjmp(fault_env))
        rc = -EFAULT;
    else {
        handling = true;
        rc = dispatch_syscall(r);
    }
    handling = false;
    if (rc != WAITING && rc != RESTORED)
        wake(cur, rc);
}

static void events(u64 time) {
    if (time - polled >= MS) {
        polled = time;
        dev_poll();
    }
    for (int i = 0; i < high; i++) {
        Task *t = tasks + i;
        if (!t->deadline || time < t->deadline)
            continue;
        if (t->state == FUTEX_WAIT)
            wake(t, -ETIMEDOUT);
        else if (t->state == SLEEP_WAIT)
            wake(t, 0);
    }
}

static Frame *schedule(int rotate) {
    for (;;) {
        reap();
        u64 time = now();
        events(time);
        if (!rotate && cur && cur->state == READY && time < quantum) { /* keep running */
        } else {
            Task *run = NULL;
            for (int i = 0; i < high; i++) {
                rot = (rot + 1) % high;
                Task *t = tasks + rot;
                if (t->state == IO_WAIT &&
                    (t->watch != change || (t->deadline && t->deadline <= time))) {
                    activate(t);
                    t->state = READY;
                    run_call();
                }
                if (t->state == READY) {
                    run = t;
                    break;
                }
            }
            if (!run) {
                __asm__ volatile("sti; hlt; cli" ::: "memory");
                notify();
                continue;
            }
            activate(run);
            quantum = now() + 4 * MS;
        }
        if (cur->pending || cur->trapsig) {
            deliver();
            if (cur->state != READY) {
                rotate = 1;
                continue;
            }
        }
        if (cur->r.ip >= USEREND || cur->r.sp >= USEREND || cur->fs >= USEREND || cur->gs >= USEREND) {
            exit_task(SIGSEGV, 1);
            continue;
        }
        wmsr(0xc0000100, cur->fs);
        wmsr(0xc0000101, cur->gs);
        if (has_avx)
            __asm__ volatile("xrstor64 %0" ::"m"(cur->fx), "a"(7), "d"(0));
        else
            __asm__ volatile("fxrstor64 %0" ::"m"(cur->fx));
        last = now();
        return &cur->r;
    }
}

Frame *trap(Frame *r) {
    if (r->vec == 14 && vm_fault(cr2(), r->err))
        return r;
    if (r->vec >= 32 && r->vec < 48) {
        if (r->vec >= 40)
            outb(0xa0, 32);
        outb(0x20, 32);
        notify();
    }
    if (!(r->cs & 3)) {
        if (r->vec >= 32 && r->vec < 48)
            return r;
        if (handling && r->vec == 14 && cr2() < USEREND) {
            logk("EFAULT tid=%d nr=%d at=%lx ip=%lx\n", cur->tid, cur->lastcall, cr2(), r->ip);
            __builtin_longjmp(fault_env, 1);
        }
        dump_regs(r);
        panic("exception in supervisor");
    }
    u64 dt = now() - last;
    cur->cpu += dt;
    proc->cpu += dt;
    cur->r = *r;
    if (has_avx)
        __asm__ volatile("xsave64 %0" : "=m"(cur->fx) : "a"(7), "d"(0));
    else
        __asm__ volatile("fxsave64 %0" : "=m"(cur->fx));
    if (r->vec == 128)
        run_call();
    else if (r->vec < 32) {
        cur->trapaddr = cr2();
        cur->code = (r->err & 1) ? 2 : 1;
        cur->trapsig = r->vec == 6 ? SIGILL : r->vec == 0 ? SIGFPE : r->vec == 3 ? SIGTRAP : SIGSEGV;
        logk("exception pid=%d t=%s nr=%d\n", proc->pid, cur->name, cur->lastcall);
        dump_regs(&cur->r);
    }
    return schedule(r->vec != 128);
}

void thread_start(void) {
    boot = now();
    cur = new_task();
    proc = new_proc();
    cur->proc = proc;
    proc->pid = cur->tid;
    proc->nthreads = 1;
    proc->init = true;
    strcp(proc->cwd, "/home/sky", CAP_PATH);
    stdio_init();
    char *env[128] = {0}, *args[] = {"/bin/sky", NULL};
    static char buf[8192];
    Node *n = lookup("/etc/sky.env");
    if (n) {
        int j = 0;
        long end = nread(n, buf, sizeof(buf) - 1, 0);
        for (int i = 0; i < end && j < 126;) {
            char *s = buf + i;
            while (i < end && buf[i] != '\n')
                i++;
            buf[i++] = 0;
            if (*s && *s != '#')
                env[j++] = s;
        }
    }
    trace_on = lookup("/etc/trace") ? number((char *)V(node_page(lookup("/etc/trace"), 0))) : 0;
    if (exec(args[0], args, env) != RESTORED)
        panic("no desktop");
    resume(schedule(1));
}
