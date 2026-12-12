#pragma once
#define _GNU_SOURCE
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include "jm.h"

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef int64_t i64;
#define PACK __attribute__((packed))
#define ALIGNED(n) __attribute__((aligned(n)))
#define NORETURN __attribute__((noreturn))
#define COUNT(x) (sizeof(x) / sizeof((x)[0]))
#define MIN(a, b)                                                                                      \
    ({                                                                                                 \
        __auto_type aa = (a);                                                                          \
        __auto_type bb = (b);                                                                          \
        aa < bb ? aa : bb;                                                                             \
    })
#define MAX(a, b)                                                                                      \
    ({                                                                                                 \
        __auto_type aa = (a);                                                                          \
        __auto_type bb = (b);                                                                          \
        aa > bb ? aa : bb;                                                                             \
    })
#define KBASE 0xffffffff80000000ul
#define DMAP 0xffff800000000000ul
#define V(x) ((void *)(DMAP + (u64)(x)))
#define P(x) ((u64)(x) - ((u64)(x) >= KBASE ? KBASE : DMAP))
#define PAGE 4096ul
#define DOWN(x) ((x) & -PAGE)
#define UP(x) DOWN((x) + PAGE - 1)
#define USEREND 0x800000000000ul
#define ULIM(x, n) ((u64)(x) >= 0x10000 && (u64)(x) < USEREND && (u64)(n) <= USEREND - (u64)(x))
#define NS 1000000000ul
#define MS 1000000ul
#define CAP_PATH 384
#define NTASK 384
#define NPROC 24
#define NFD 1024
#define NVM 8192
#define WAITING (-8192L)
#define RESTORED (-8193L)
#define TRACE(...)                                                                                     \
    do {                                                                                               \
        if (trace_on)                                                                                  \
            logk(__VA_ARGS__);                                                                         \
    } while (0)
extern int trace_on, has_avx;
#define inout(s, t)                                                                                    \
    static inline t in##s(u16 p) {                                                                     \
        t v;                                                                                           \
        __asm__ volatile("in" #s " %w1,%0" : "=a"(v) : "Nd"(p));                                       \
        return v;                                                                                      \
    }                                                                                                  \
    static inline void out##s(u16 p, t v) {                                                            \
        __asm__ volatile("out" #s " %0,%w1" ::"a"(v), "Nd"(p));                                        \
    }

inout(b, u8) inout(w, u16) inout(l, u32) static inline u64 rdtsc(void) {
    u32 a, d;
    __asm__ volatile("rdtsc" : "=a"(a), "=d"(d));
    return a + ((u64)d << 32);
}

static inline void wmsr(u32 n, u64 a) {
    __asm__ volatile("wrmsr" ::"c"(n), "a"((u32)a), "d"((u32)(a >> 32)));
}

static inline u64 cr2(void) {
    u64 x;
    __asm__ volatile("mov %%cr2,%0" : "=r"(x));
    return x;
}

static inline void as_set(u64 x) {
    __asm__ volatile("mov %0,%%cr3" ::"r"(x) : "memory");
}

static inline void invl(u64 x) {
    __asm__ volatile("invlpg (%0)" ::"r"(x) : "memory");
}

static inline void relax(void) {
    __asm__ volatile("pause");
}

static inline bool same(const char *a, const char *b) {
    return !strcmp(a, b);
}

static inline bool prefix(const char *a, const char *b) {
    return !strncmp(a, b, strlen(b));
}

int fmt(char *, size_t, const char *, ...);
void strcp(char *, const char *, size_t);
void logk(const char *, ...);
void NORETURN panic(const char *, ...);
void serial(const void *, u64);
unsigned number(const char *);
u64 now(void), wall(void), clk(int);
u64 ns(const struct timespec *);
void tots(u64, struct timespec *);
u64 random64(void);
void io_tick(void);
u32 pci_find(u16, u16);
u32 pci_rd(u32, int);
void pci_wr(u32, int, u32);
void drivers_init(void);
int disk_io(u32 lba, void *buf, u32 blocks, int wr);
int disk_sync(void);
extern struct jm_info info;
void dev_poll(void);
long device_read(void *, u64);
long device_ctl(int, u64);
long sound_write(const void *, u64);
int dev_ready(int);
u64 phys_screen(void);

typedef struct {
    u64 r15, r14, r13, r12, r11, r10, r9, r8, bp, di, si, dx, cx, bx, ax, vec, err, ip, cs, flags, sp,
        ss;
} Frame;

typedef struct Node {
    char name[CAP_PATH];
    u64 size, mtime;
    u32 mode, lba, refs, pg, ino, version;
    int pathlink;
    bool used, permanent, dirty, unlinked;
} Node;
typedef struct File File;

typedef struct {
    File *f;
    u32 flags;
} Fd;

typedef struct {
    u64 start, end, off;
    Node *node;
    u32 prot, flags;
} Area;

typedef struct {
    u64 fn, flags, rest, mask;
} SigAct;

typedef struct Proc {
    int pid, ppid, status, nthreads, uid;
    bool dead, init;
    char exe[CAP_PATH], cwd[CAP_PATH], cmdline[1024];
    int cmdlen;
    u64 cr3, basebrk, brk, stack, rss, cpu;
    SigAct act[65];
    Fd fds[NFD];
    int narea;
    Area area[NVM];
} Proc;

enum { UNUSED, READY, IO_WAIT, FUTEX_WAIT, SLEEP_WAIT, CHILD_WAIT, VFORK_WAIT, DEAD };

typedef struct Task {
    Frame r;
    u8 fx[832] ALIGNED(64);
    Proc *proc;
    u64 fs, gs, cleartid, robust, mask, pending, cpu, deadline, watch, addr, trapaddr;
    u32 bitset;
    int tid, state, vchild, trapsig, code, lastcall;
    stack_t alt;
    char name[32];
} Task;

extern Task *cur, tasks[];
extern Proc *proc, procs[];
extern u64 change;

static inline void notify(void) {
    change++;
}

static inline bool expired(void) {
    return cur->deadline && now() >= cur->deadline;
}

long block(int, u64);
void wake(Task *, long);
void exit_task(int status, int group);
long signal_send(int, int);
int futex_wake(u64, int, u32);
void thread_start(void) NORETURN;
long dispatch_syscall(Frame *);
long async_call(int, u64, u64, u64, u64, u64, u64);
long vfs_call(int, u64, u64, u64, u64, u64, u64);
long abi_call(int, u64, u64, u64, u64, u64, u64);
extern void resume(Frame *) NORETURN;
void dump_regs(Frame *);
void memory_init(void);
u64 page(void);
void hold(u64);
void drop(u64);
void *small(void);
void release(void *);
void as_init(Proc *);
void as_copy(Proc *, Proc *);
void as_destroy(Proc *);
bool vm_fault(u64, u64);
Area *area_lookup(u64);
long vm_map(u64, u64, int, int, Node *, u64);
long vm_unmap(u64, u64);
long vm_protect(u64, u64, int);
long vm_clear(u64, u64);
long vm_remap(u64, u64, u64, u64, u64);
long exec(const char *, char *const *, char *const *);
void fs_init(void);
int fs_flush(void);
int node_flush(Node *);
Node *lookup(const char *);
Node *make_node(const char *, u32);
Node *anonymous(void);
void node_ref(Node *);
void node_put(Node *);
u64 node_page(Node *, u64);
long nread(Node *, void *, u64, u64);
long nwrite(Node *, const void *, u64, u64);
int resize(Node *, u64);
int pathof(int, const char *, char *);
int vfs_open(int, const char *, u32, u32);
void stdio_init(void);

enum {
    REG = 1,
    CONSOLE,
    NULLF,
    ZEROF,
    RNG,
    SCREEN,
    INPUT,
    SOUND,
    PIPE_IN,
    PIPE_OUT,
    LOCAL,
    INET,
    EVENT,
    TIMER,
    EPOLL,
    INOTIFY,
    PIDFD,
    SIGFD
};

struct File {
    int kind, refs, flags;
    u64 off, aux;
    Node *node;
    void *priv;
};

File *file_new(int, int);
void file_put(File *);
int fdnew(File *, int, int);
int install(File *, int);
void fdclose(Proc *, int);

static inline File *fd(int n) {
    return (unsigned)n < NFD ? proc->fds[n].f : NULL;
}

long ioread(File *, void *, u64, int);
long iowrite(File *, const void *, u64, int);
long read_fd(File *, void *, u64);
long write_fd(File *, const void *, u64);
void io_free(File *);
int readiness(File *);
void net_init(void);
void net_poll(void);
long net_socket(int, int, int);
int net_ready(File *);
void net_free(File *);
long net_op(File *, int, u64, u64, u64, u64);
long net_io(File *, void *, size_t, int, int, struct sockaddr *, u32 *);
