/* Daybreak FS: immutable extents plus dual-catalogue, copy-on-commit home volume.
 * Open file descriptions and mappings hold nodes independently of names. */
#include "k.h"
#include <sys/syscall.h>
#include <sys/statfs.h>
#include <sys/ioctl.h>
#include <dirent.h>
#define MAXN 6144
#define BANK0 1048576u
#define NBANK 384u
#define FIRST (BANK0 + 2 * (NBANK + 8))
#define LAST 2097152u

struct record {
    u64 size, mtime;
    u32 lba, mode;
    char path[CAP_PATH];
    u8 pad[104];
};

struct header {
    char sign[8];
    u32 count, generation, crc;
    u8 pad[492];
};

_Static_assert(sizeof(struct record) == 512 && sizeof(struct header) == 512, "disk ABI");
static Node nodes[MAXN];
static int high;
static u32 nonce = 500, gen;
static struct header super, prev;
static struct record records[NBANK] ALIGNED(4096);
/* The working map includes the committed extents until the new header is
 * on disk. Failed transactions must not strand any tentative allocations. */
static u8 bitmap[(LAST - FIRST) / 8], checkpoint[(LAST - FIRST) / 8];
static bool modified;

static u32 digest(const void *p, unsigned n) {
    u32 h = 2166136261u;
    const u8 *v = p;
    while (n--)
        h = (h ^ *v++) * 16777619u;
    return h;
}

static int disk(u32 lba, void *b, u32 sectors, int wr) {
    while (sectors) {
        int n = MIN(64u, sectors);
        if (disk_io(lba, b, n, wr) < 0)
            return -EIO;
        b += n * 512;
        lba += n;
        sectors -= n;
    }
    return 0;
}

static void mark(u32 start, u64 size, int yes) {
    if (start < FIRST || start >= LAST || UP(size) > (u64)(LAST - start) * 512)
        return;
    for (u32 i = 0; i < UP(size) / PAGE; i++)
        bitmap[(start - FIRST) / 8 + i] = yes;
}

static u32 extent(u32 size) {
    u32 run = 0;
    if (!size)
        return 0;
    for (u32 i = 0; i < (LAST - FIRST) / 8; i++) {
        if (bitmap[i])
            run = 0;
        else if (++run == size)
            return FIRST + (i + 1 - size) * 8;
    }
    return 0;
}

static bool home(const char *p) {
    return prefix(p, "/home/") && !prefix(p, "/home/sky/.cache");
}

static Node *alloc_node(void) {
    int i = high;
    if (i >= MAXN || i > 1500)
        for (i = 0; i < high && nodes[i].used; i++)
            ;
    if (i >= MAXN)
        return NULL;
    if (i == high)
        high++;
    Node *n = nodes + i;
    memset(n, 0, sizeof(*n));
    n->used = true;
    n->ino = nonce++;
    n->mtime = wall();
    return n;
}

Node *lookup(const char *path) {
    for (int i = 0; i < high; i++) {
        Node *n = nodes + i;
        if (n->used && !n->unlinked && n->name[1] == path[1] && same(n->name, path))
            return n;
    }
    return NULL;
}

static int home_count(void) {
    int n = 0;
    for (int i = 0; i < high; i++)
        if (nodes[i].used && nodes[i].permanent && !nodes[i].unlinked)
            n++;
    return n;
}

Node *make_node(const char *path, u32 mode) {
    if (home(path) && home_count() >= NBANK)
        return NULL;
    Node *n = alloc_node();
    if (!n)
        return NULL;
    n->mode = mode;
    strcp(n->name, path, sizeof(n->name));
    n->permanent = home(path);
    if (n->permanent)
        modified = true;
    return n;
}

Node *anonymous(void) {
    Node *n = alloc_node();
    if (!n)
        panic("anonymous nodes");
    n->mode = S_IFREG | 0600;
    n->refs = 1;
    n->unlinked = true;
    return n;
}

void node_ref(Node *n) {
    if (n)
        n->refs++;
}

static u32 *slot(Node *n, u32 i, int mk) {
    if (i >= 1024 * 1024)
        return NULL;
    if (!n->pg) {
        if (!mk)
            return NULL;
        n->pg = page();
    }
    u32 *m = V(n->pg);
    if (!m[i / 1024]) {
        if (!mk)
            return NULL;
        m[i / 1024] = page();
    }
    return (u32 *)V(m[i / 1024]) + i % 1024;
}

static void discard(Node *n, u64 from) {
    if (!n->pg)
        return;
    u32 *m = V(n->pg);
    for (int i = from / 1024; i < 1024; i++)
        if (m[i]) {
            u32 *v = V(m[i]);
            for (int j = MAX(0, (int)from - i * 1024); j < 1024; j++)
                if (v[j]) {
                    drop(v[j]);
                    v[j] = 0;
                }
            if (i * 1024 >= (int)from) {
                drop(m[i]);
                m[i] = 0;
            }
        }
    if (!from) {
        drop(n->pg);
        n->pg = 0;
    }
}

void node_put(Node *n) {
    if (!n)
        return;
    if (!n->refs)
        panic("node ref %s", n->name);
    if (!--n->refs && n->unlinked) {
        discard(n, 0);
        n->used = false;
    }
}

static void unlink_node(Node *n) {
    node_ref(n);
    n->unlinked = true;
    if (n->permanent)
        modified = true;
    n->permanent = false;
    node_put(n);
}

u64 node_page(Node *n, u64 off) {
    u32 *e = slot(n, off / PAGE, 1);
    if (!e)
        return 0;
    if (!*e) {
        *e = page();
        if (n->lba && off < UP(n->version)) {
            if (disk_io(n->lba + off / 512, V(*e), 8, 0))
                panic("read %s at %lu", n->name, off);
        }
    }
    return *e;
}

long nread(Node *n, void *p, u64 size, u64 off) {
    if (off >= n->size)
        return 0;
    size = MIN(size, n->size - off);
    u64 a = 0;
    while (a < size) {
        u64 z = off & (PAGE - 1), m = MIN(PAGE - z, size - a);
        u64 pg = node_page(n, DOWN(off));
        if (!pg)
            return a ? a : -EIO;
        memcpy(p + a, V(pg) + z, m);
        off += m;
        a += m;
    }
    return a;
}

long nwrite(Node *n, const void *p, u64 size, u64 off) {
    if (n->lba && n->lba < BANK0)
        return -EROFS;
    if (off > 1ul << 30 || size > (1ul << 30) - off)
        return -EFBIG;
    u64 a = 0;
    while (a < size) {
        u64 z = off & (PAGE - 1), m = MIN(PAGE - z, size - a);
        u64 pg = node_page(n, DOWN(off));
        if (!pg)
            return a ? a : -ENOSPC;
        memcpy(V(pg) + z, p + a, m);
        off += m;
        a += m;
    }
    n->size = MAX(n->size, off);
    n->mtime = wall();
    n->dirty = true;
    if (n->permanent)
        modified = true;
    return a;
}

int resize(Node *n, u64 len) {
    if (len > 1ul << 30)
        return -EFBIG;
    if (n->lba && n->lba < BANK0)
        return -EROFS;
    if (len < n->size) {
        discard(n, UP(len) / PAGE);
        if (len % PAGE)
            memset(V(node_page(n, DOWN(len))) + len % PAGE, 0, PAGE - len % PAGE);
        if (n->version > len)
            n->version = len;
    }
    n->size = len;
    n->dirty = true;
    n->mtime = wall();
    if (n->permanent)
        modified = true;
    return 0;
}

static int commit_home(void) {
    int count = 0;
    u64 used = 0;
    for (int i = 0; i < high; i++) {
        Node *n = nodes + i;
        if (!n->used || n->unlinked || !n->permanent)
            continue;
        if (count >= NBANK)
            return -ENOSPC;
        struct record *r = records + count++;
        memset(r, 0, sizeof(*r));
        r->mode = n->mode;
        r->size = n->size;
        r->mtime = n->mtime;
        r->lba = n->lba;
        strcp(r->path, n->name, CAP_PATH);
        used += UP(n->size);
        if (n->dirty) {
            r->lba = extent(UP(n->size) / PAGE);
            if (n->size && !r->lba)
                return -ENOSPC;
            mark(r->lba, n->size, 1);
            for (u64 off = 0; off < n->size; off += PAGE)
                if (disk(r->lba + off / 512, V(node_page(n, off)), 8, 1))
                    return -EIO;
        }
    }
    u32 seq = gen + 1, at = BANK0 + (seq & 1) * (NBANK + 8);
    struct header h = {"JMHOME1", count, seq, digest(records, count * 512), {0}};
    /* Flush the new data + records before publishing their generation. */
    if (disk(at + 1, records, count, 1) || disk_sync() || disk(at, &h, 1, 1) || disk_sync())
        return -EIO;
    memset(bitmap, 0, sizeof(bitmap));
    gen = seq;
    modified = false;
    for (int i = 0; i < count; i++) {
        struct record *r = records + i;
        Node *n = lookup(r->path);
        n->lba = r->lba;
        n->version = n->size;
        n->dirty = false;
        mark(r->lba, r->size, 1);
    }
    /* An anonymous open handle can outlive unlink or replacement. Its
     * uncached pages still read the old extent until the final close. */
    for (int i = 0; i < high; i++) {
        Node *n = nodes + i;
        if (n->used && !n->permanent && n->lba >= FIRST)
            mark(n->lba, n->version, 1);
    }
    info.disk_bytes = used;
    info.free_bytes = (LAST - FIRST) * 512ul - used;
    info.files = count;
    TRACE("JMFS generation %u : %u files\n", seq, count);
    return 0;
}

int fs_flush(void) {
    if (!modified)
        return 0;
    memcpy(checkpoint, bitmap, sizeof(bitmap));
    int rc = commit_home();
    if (rc) {
        memcpy(bitmap, checkpoint, sizeof(bitmap));
        logk("JMFS commit failed: %d\n", rc);
    }
    return rc;
}

int node_flush(Node *n) {
    return n && n->permanent && !n->unlinked ? fs_flush() : 0;
}

/* Ignore an invalid home bank and try its predecessor. Never let a disk
 * record point at the boot loader or the immutable half of the disk. */
static bool sane_home(u32 count) {
    for (u32 i = 0; i < count; i++) {
        struct record *r = records + i;
        if (r->path[CAP_PATH - 1] || !home(r->path) || (!S_ISREG(r->mode) && !S_ISDIR(r->mode)))
            return false;
        if (r->size > (u64)(LAST - FIRST) * 512)
            return false;
        if (r->size && (r->lba < FIRST || (r->lba & 7) || r->lba >= LAST ||
                        UP(r->size) > (u64)(LAST - r->lba) * 512))
            return false;
        if (!r->size && r->lba)
            return false;
        for (u32 j = 0; j < i; j++)
            if (same(r->path, records[j].path))
                return false;
    }
    return true;
}

static void mountrec(struct record *r, int ro) {
    if (!r->path[0] || r->path[CAP_PATH - 1] || r->size > 1ul << 30)
        return;
    Node *n = make_node(r->path, r->mode);
    if (!n)
        panic("too many files");
    n->size = r->size;
    n->version = n->size;
    n->lba = r->lba;
    n->mtime = r->mtime;
    n->permanent = !ro;
    if (!ro) {
        mark(r->lba, r->size, 1);
        info.disk_bytes += UP(n->size);
        info.files++;
    }
}

void fs_init(void) {
    if (disk(2048, &super, 1, 0) || !same(super.sign, "JMROOT1") || super.count >= MAXN)
        panic("JMFS bad system catalogue %x", *(u32 *)&super);
    for (u32 i = 0; i < super.count; i += NBANK) {
        u32 n = MIN(NBANK, super.count - i);
        if (disk(2049 + i, records, n, 0))
            panic("JMFS index");
        for (int j = 0; j < (int)n; j++)
            mountrec(records + j, 1);
    }
    u32 index = 0;
    for (u32 bank = 0; bank < 2; bank++) {
        u32 at = BANK0 + bank * (NBANK + 8);
        if (!disk(at, &prev, 1, 0) && !memcmp(prev.sign, "JMHOME1", 8) && prev.generation > gen &&
            prev.count <= NBANK && !disk(at + 1, records, prev.count, 0) &&
            prev.crc == digest(records, prev.count * 512) && sane_home(prev.count)) {
            gen = prev.generation;
            index = at;
        }
    }
    if (index) {
        disk(index, &prev, 1, 0);
        disk(index + 1, records, prev.count, 0);
        for (int i = 0; i < (int)prev.count; i++)
            mountrec(records + i, 0);
    }
    info.free_bytes = (LAST - FIRST) * 512ul - info.disk_bytes;
    modified = false;

    static const struct {
        char *path;
        int kind;
    } devs[] = {{"/dev/null", NULLF},  {"/dev/zero", ZEROF},  {"/dev/random", RNG},
                {"/dev/urandom", RNG}, {"/dev/fb0", SCREEN},  {"/dev/events", INPUT},
                {"/dev/pcm", SOUND},   {"/dev/tty", CONSOLE}, {"/dev/console", CONSOLE}};

    for (unsigned i = 0; i < COUNT(devs); i++) {
        Node *n = make_node(devs[i].path, S_IFCHR | 0666);
        n->pathlink = devs[i].kind;
    }
    logk("JMFS system %u entries, home generation %u, %u entries\n", super.count, gen, info.files);
}

static Node *dynamic(const char *p) {
    if (!prefix(p, "/proc/"))
        return NULL;
    Node *n = anonymous();
    strcp(n->name, p, CAP_PATH);
    char b[1024];
    int k = 0;
    if (same(p, "/proc/self/maps") || same(p, "/proc/self/smaps")) {
        for (int i = 0; i < proc->narea; i++) {
            Area *a = proc->area + i;
            u32 r = a->prot;
            k = fmt(b, sizeof(b), "%08lx-%08lx %c%c%c%c %08lx 00:00 %u    %s\n", a->start, a->end,
                    r & 1 ? 'r' : '-', r & 2 ? 'w' : '-', r & 4 ? 'x' : '-',
                    a->flags & MAP_SHARED ? 's' : 'p', a->off, a->node ? a->node->ino : 0,
                    a->node                 ? a->node->name
                    : a->end == proc->stack ? "[stack]"
                                            : "");
            nwrite(n, b, k, n->size);
        }
        return n;
    } else if (same(p, "/proc/self/cmdline")) {
        nwrite(n, proc->cmdline, proc->cmdlen, 0);
        return n;
    } else if (same(p, "/proc/self/statm"))
        k = fmt(b, 1024, "%lu %lu 0 0 0 %lu 0\n", proc->rss, proc->rss, proc->rss);
    else if (same(p, "/proc/self/status"))
        k = fmt(b, 1024, "Name:\t%s\nPid:\t%d\nThreads:\t%d\nVmRSS:\t%lu kB\n", cur->name, proc->pid,
                proc->nthreads, proc->rss * 4);
    else if (same(p, "/proc/self/stat"))
        k = fmt(b, 1024,
                "%d (%s) R %d 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 %d 0 1 0 %lu 0 0 0 %lu 0 0 0 0 0 0 0 0 0 "
                "0 0\n",
                proc->pid, cur->name, proc->ppid, proc->nthreads, proc->rss, proc->stack);
    else if (same(p, "/proc/meminfo"))
        k = fmt(b, 1024,
                "MemTotal: %u kB\nMemFree: %u kB\nMemAvailable: %u kB\nBuffers: 0 kB\nCached: 0 "
                "kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n",
                info.ram_mib * 1024, (info.ram_mib - info.used_mib) * 1024,
                (info.ram_mib - info.used_mib) * 1024);
    else {
        node_put(n);
        return NULL;
    }
    nwrite(n, b, k, 0);
    return n;
}

int pathof(int base, const char *s, char *p) {
    if (!s)
        return -EFAULT;
    char raw[CAP_PATH * 2];
    if (strnlen(s, CAP_PATH) >= CAP_PATH)
        return -ENAMETOOLONG;
    if (*s == '/')
        strcp(raw, s, sizeof(raw));
    else {
        const char *dir = proc->cwd;
        if (base != AT_FDCWD) {
            File *f = fd(base);
            if (!f || !f->node)
                return -EBADF;
            dir = f->node->name;
        }
        fmt(raw, sizeof(raw), "%s/%s", dir, s);
    }
    int i = 1;
    p[0] = '/';
    s = raw;
    while (*s) {
        while (*s == '/')
            s++;
        if (!*s)
            break;
        const char *begin = s;
        while (*s && *s != '/')
            s++;
        int n = s - begin;
        if (n == 1 && *begin == '.')
            continue;
        if (n == 2 && !memcmp(begin, "..", 2)) {
            while (i > 1 && p[--i] != '/')
                ;
            continue;
        }
        if (i > 1)
            p[i++] = '/';
        if (i + n >= CAP_PATH)
            return -ENAMETOOLONG;
        memcpy(p + i, begin, n);
        i += n;
    }
    p[i] = 0;
    if (prefix(p, "/proc/") && p[6] >= '0' && p[6] <= '9' && number(p + 6) == (unsigned)proc->pid) {
        char *t = strchr(p + 6, '/');
        if (t) {
            fmt(raw, sizeof(raw), "/proc/self%s", t);
            strcp(p, raw, CAP_PATH);
        }
    }
    return 0;
}

static const char *link_path(char *p) {
    if (same(p, "/proc/self/exe"))
        return proc->exe;
    if (same(p, "/proc/self/cwd"))
        return proc->cwd;
    if (prefix(p, "/proc/self/fd/")) {
        File *f = fd(number(p + 14));
        if (f && f->node)
            return f->node->name;
    }
    return NULL;
}

#define NFILE 4096
static File files[NFILE];

File *file_new(int kind, int fl) {
    for (int i = 0; i < NFILE; i++)
        if (!files[i].refs) {
            files[i] = (File){.kind = kind, .refs = 1, .flags = fl & ~O_CLOEXEC};
            return files + i;
        }
    return NULL;
}

void file_put(File *f) {
    if (!f || --f->refs)
        return;
    if (f->node) {
        node_flush(f->node);
        node_put(f->node);
    }
    if (f->priv)
        io_free(f);
    f->kind = 0;
    notify();
}

int fdnew(File *f, int start, int ce) {
    if (!f)
        return -ENFILE;
    if (start < 0)
        return -EINVAL;
    for (int i = start; i < NFD; i++)
        if (!fd(i)) {
            proc->fds[i] = (Fd){f, ce ? 1 : 0};
            f->refs++;
            return i;
        }
    return -EMFILE;
}

int install(File *f, int ce) {
    int i = fdnew(f, 0, ce);
    if (f)
        file_put(f);
    return i;
}

void fdclose(Proc *p, int n) {
    File *f = p->fds[n].f;
    p->fds[n] = (Fd){0};
    file_put(f);
}

void stdio_init(void) {
    install(file_new(NULLF, 0), 0);
    install(file_new(CONSOLE, 1), 0);
    install(file_new(CONSOLE, 1), 0);
}

int vfs_open(int base, const char *path, u32 flags, u32 mode) {
    char p[CAP_PATH];
    int err = pathof(base, path, p);
    if (err)
        return err;
    if (!*path)
        return -ENOENT;
    if (prefix(p, "/proc/self/fd/")) {
        File *f = fd(number(p + 14));
        if (f && !f->node)
            return fdnew(f, 0, flags & O_CLOEXEC);
    }
    const char *link = link_path(p);
    Node *n = lookup(link ? link : p);
    int tmp = (flags & O_TMPFILE) == O_TMPFILE;
    if (tmp)
        n = anonymous();
    else if (n && (flags & O_EXCL) && (flags & O_CREAT))
        return -EEXIST;
    if (!n)
        n = dynamic(p);
    if (!n && (flags & O_CREAT)) {
        n = make_node(p, S_IFREG | (mode & 0777));
        if (!n)
            return -ENOSPC;
    }
    if (!n) {
        if (trace_on > 1)
            logk("miss %s\n", p);
        return -ENOENT;
    }
    if (!tmp && (flags & O_DIRECTORY) && !S_ISDIR(n->mode))
        return -ENOTDIR;
    if (flags & O_TRUNC) {
        err = resize(n, 0);
        if (err)
            return err;
    }
    File *f = file_new(n->pathlink ? n->pathlink : REG, flags);
    if (!f)
        return -ENFILE;
    f->node = n;
    if (!n->unlinked)
        node_ref(n);
    int id = install(f, flags & O_CLOEXEC);
    if (trace_on > 1)
        logk("open %s : %d\n", p, id);
    return id;
}

static void node_stat(Node *n, struct stat *st) {
    memset(st, 0, sizeof(*st));
    st->st_dev = 1;
    st->st_ino = n ? n->ino : 4;
    st->st_mode = n ? n->mode : S_IFSOCK | 0600;
    st->st_nlink = 1;
    st->st_uid = st->st_gid = 1000;
    st->st_size = n ? n->size : 0;
    st->st_blksize = 4096;
    st->st_blocks = (st->st_size + 511) / 512;
    st->st_mtime = st->st_ctime = st->st_atime = n ? n->mtime / NS : wall() / NS;
}

static int getstat(int base, const char *path, struct stat *st, int flags) {
    if ((!path || !*path) && (flags & AT_EMPTY_PATH) && base != AT_FDCWD) {
        File *f = fd(base);
        if (!f)
            return -EBADF;
        node_stat(f->node, st);
        return 0;
    }
    char p[CAP_PATH];
    int err = pathof(base, path ? path : "", p);
    if (err)
        return err;
    const char *q = link_path(p);
    if (q && (flags & AT_SYMLINK_NOFOLLOW)) {
        node_stat(NULL, st);
        st->st_mode = S_IFLNK | 0777;
        st->st_size = strlen(q);
        return 0;
    }
    Node *n = lookup(q ? q : p);
    if (!n)
        n = dynamic(p);
    if (!n)
        return -ENOENT;
    node_stat(n, st);
    if (n->unlinked)
        node_put(n);
    return 0;
}

static int dents(File *f, void *buf, u64 len) {
    if (!f || !f->node)
        return -EBADF;
    Node *dir = f->node;
    if (!S_ISDIR(dir->mode))
        return -ENOTDIR;
    unsigned size = 0, pre = strlen(dir->name);
    for (; f->off < (u64)high + 2; f->off++) {
        Node *n = dir;
        const char *name = ".";
        if (f->off == 1)
            name = "..";
        else if (f->off > 1) {
            n = nodes + f->off - 2;
            if (!n->used || n->unlinked || !prefix(n->name, dir->name))
                continue;
            name = n->name + pre;
            if (pre > 1) {
                if (*name != '/')
                    continue;
                name++;
            }
            if (!*name || strchr(name, '/'))
                continue;
        }
        int bytes = (offsetof(struct dirent64, d_name) + strlen(name) + 8) & ~7;
        if (bytes + size > len)
            break;
        struct dirent64 *d = buf + size;
        d->d_ino = n->ino;
        d->d_type = (n->mode >> 12) & 15;
        d->d_off = f->off + 1;
        d->d_reclen = bytes;
        memcpy(d->d_name, name, strlen(name) + 1);
        size += bytes;
    }
    return size;
}

long read_fd(File *f, void *p, u64 len) {
    if (!f)
        return -EBADF;
    if (!len)
        return 0;
    long k;
    switch (f->kind) {
        case REG:
            if (S_ISDIR(f->node->mode))
                return -EISDIR;
            k = nread(f->node, p, len, f->off);
            if (k > 0)
                f->off += k;
            return k;
        case NULLF:
        case CONSOLE:
            return 0;
        case ZEROF:
            memset(p, 0, len);
            return len;
        case RNG:
            for (u64 i = 0; i < len; i += 8) {
                u64 r = random64();
                memcpy(p + i, &r, MIN(len - i, 8ul));
            }
            return len;
        case INPUT:
            k = device_read(p, len);
            break;
        default:
            k = ioread(f, p, len, 0);
    }
    return k == -EAGAIN && !(f->flags & O_NONBLOCK) ? block(IO_WAIT, 0) : k;
}

long write_fd(File *f, const void *p, u64 len) {
    if (!f)
        return -EBADF;
    if (!len)
        return 0;
    long k;
    switch (f->kind) {
        case REG:
            if (f->flags & O_APPEND)
                f->off = f->node->size;
            k = nwrite(f->node, p, len, f->off);
            if (k > 0)
                f->off += k;
            return k;
        case NULLF:
        case ZEROF:
        case RNG:
            return len;
        case CONSOLE:
            serial(p, len);
            return len;
        case SOUND:
            k = sound_write(p, len);
            break;
        default:
            k = iowrite(f, p, len, 0);
    }
    return k == -EAGAIN && !(f->flags & O_NONBLOCK) ? block(IO_WAIT, 0) : k;
}

static long fcntl_op(int id, int op, u64 arg) {
    File *f = fd(id);
    if (!f)
        return -EBADF;
    switch (op) {
        case F_DUPFD:
        case F_DUPFD_CLOEXEC:
            return fdnew(f, arg, op == F_DUPFD_CLOEXEC);
        case F_GETFD:
            return proc->fds[id].flags;
        case F_SETFD:
            proc->fds[id].flags = arg & 1;
            return 0;
        case F_GETFL:
            return f->flags;
        case F_SETFL:
            f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK)) | (arg & (O_APPEND | O_NONBLOCK));
            return 0;
        case F_GETLK:
        case F_OFD_GETLK:
            ((struct flock *)arg)->l_type = F_UNLCK;
            return 0;
        case F_SETLK:
        case F_SETLKW:
        case F_OFD_SETLK:
        case F_OFD_SETLKW:
            return 0;
        case F_GET_SEALS:
            return f->aux;
        case F_ADD_SEALS:
            f->aux |= arg;
            return 0;
        case F_GETPIPE_SZ:
            return 65536;
        case F_SETPIPE_SZ:
            return arg;
        default:
            return -EINVAL;
    }
}

static long rwvec(File *f, struct iovec *iov, int n, int wr, int pos, u64 off) {
    if (!f)
        return -EBADF;
    long sum = 0;
    if (n > 1024 || n < 0)
        return -EINVAL;
    for (int i = 0; i < n; i++) {
        u64 len = iov[i].iov_len;
        void *p = iov[i].iov_base;
        if (!len)
            continue;
        if (!ULIM(p, len))
            return -EFAULT;
        long x;
        if (pos && f->node)
            x = wr ? nwrite(f->node, p, len, off + sum) : nread(f->node, p, len, off + sum);
        else
            x = wr ? write_fd(f, p, len) : read_fd(f, p, len);
        if (x < 0) {
            if (sum && x == WAITING)
                cur->state = READY;
            return sum ? sum : x;
        }
        sum += x;
        if ((u64)x != len)
            break;
    }
    return sum;
}

long vfs_call(int nr, u64 a, u64 b, u64 c, u64 d, u64 e, u64 g) {
    File *f = fd(a);
    struct stat st;
    int rc;
    char p[CAP_PATH], q[CAP_PATH];
    Node *n;
#define pathat(x, y, z)                                                                                \
    do {                                                                                               \
        rc = pathof((x), (char *)(y), (z));                                                            \
        if (rc)                                                                                        \
            return rc;                                                                                 \
    } while (0)
    switch (nr) {
        case SYS_read:
            return read_fd(f, (void *)b, c);
        case SYS_write:
            return write_fd(f, (void *)b, c);
        case SYS_readv:
        case SYS_writev:
        case SYS_preadv:
        case SYS_pwritev:
        case SYS_preadv2:
        case SYS_pwritev2:
            return rwvec(f, (void *)b, c, nr == SYS_writev || nr == SYS_pwritev || nr == SYS_pwritev2,
                         nr >= SYS_preadv, d);
        case SYS_pread64:
        case SYS_pwrite64:
            if (!f || !f->node)
                return -EBADF;
            return nr == SYS_pread64 ? nread(f->node, (void *)b, c, d)
                                     : nwrite(f->node, (void *)b, c, d);
        case SYS_open:
            return vfs_open(AT_FDCWD, (void *)a, b, c);
        case SYS_openat:
            return vfs_open(a, (void *)b, c, d);
        case SYS_creat:
            return vfs_open(AT_FDCWD, (void *)a, O_WRONLY | O_TRUNC | O_CREAT, b);
        case SYS_memfd_create:
            f = file_new(REG, O_RDWR);
            if (!f)
                return -ENFILE;
            f->node = anonymous();
            fmt(f->node->name, CAP_PATH, "/memfd:%s", (char *)a);
            return install(f, b & 1);
        case SYS_close:
            if (!f)
                return -EBADF;
            fdclose(proc, a);
            return 0;
        case SYS_close_range:
            for (u32 i = a; i <= b && i < NFD; i++)
                if (fd(i)) {
                    if (c & 4)
                        proc->fds[i].flags = 1;
                    else
                        fdclose(proc, i);
                }
            return 0;
        case SYS_dup:
            return f ? fdnew(f, 0, 0) : -EBADF;
        case SYS_dup2:
        case SYS_dup3:
            if (!f || b >= NFD)
                return -EBADF;
            if (a == b)
                return nr == SYS_dup2 ? (long)b : -EINVAL;
            fdclose(proc, b);
            return fdnew(f, b, nr == SYS_dup3 && (c & O_CLOEXEC));
        case SYS_fcntl:
            return fcntl_op(a, b, c);
        case SYS_lseek:
            if (!f)
                return -EBADF;
            if (!f->node)
                return -ESPIPE;
            if (c == SEEK_END)
                b += f->node->size;
            else if (c == SEEK_CUR)
                b += f->off;
            else if (c != SEEK_SET)
                return -EINVAL;
            if ((long)b < 0)
                return -EINVAL;
            return f->off = b;
        case SYS_ioctl:
            if (!f)
                return -EBADF;
            if (f->kind == INPUT || f->kind == SCREEN || f->kind == SOUND)
                return device_ctl(b, c);
            if (b == FIONBIO) {
                if (*(int *)c)
                    f->flags |= O_NONBLOCK;
                else
                    f->flags &= ~O_NONBLOCK;
                return 0;
            }
            if (b == FIONREAD) {
                *(int *)c = f->node ? (int)(f->node->size - f->off) : (readiness(f) & 1);
                return 0;
            }
            if (b == FIOCLEX || b == FIONCLEX) {
                proc->fds[a].flags = b == FIOCLEX;
                return 0;
            }
            return -ENOTTY;
        case SYS_flock:
            return f ? 0 : -EBADF;
        case SYS_fstat:
            if (!f)
                return -EBADF;
            node_stat(f->node, (void *)b);
            return 0;
        case SYS_stat:
        case SYS_lstat:
            return getstat(AT_FDCWD, (void *)a, (void *)b, nr == SYS_stat ? 0 : AT_SYMLINK_NOFOLLOW);
        case SYS_newfstatat:
            return getstat(a, (void *)b, (void *)c, d);
        case SYS_statx: {
            rc = getstat(a, (void *)b, &st, c);
            if (rc)
                return rc;
            struct statx *x = (void *)e;
            memset(x, 0, sizeof(*x));
            x->stx_mask = STATX_BASIC_STATS;
            x->stx_blksize = 4096;
            x->stx_dev_minor = 1;
            x->stx_mode = st.st_mode;
            x->stx_ino = st.st_ino;
            x->stx_uid = x->stx_gid = 1000;
            x->stx_size = st.st_size;
            x->stx_blocks = st.st_blocks;
            x->stx_nlink = 1;
            x->stx_mtime.tv_sec = x->stx_atime.tv_sec = x->stx_ctime.tv_sec = st.st_mtime;
            return 0;
        }
        case SYS_statfs:
        case SYS_fstatfs: {
            struct statfs *t = (void *)b;
            memset(t, 0, sizeof(*t));
            t->f_type = 0x4a4d4653;
            t->f_bsize = t->f_frsize = PAGE;
            t->f_blocks = (LAST - FIRST) / 8;
            t->f_bavail = t->f_bfree = info.free_bytes / PAGE;
            t->f_files = NBANK;
            t->f_ffree = NBANK - info.files;
            t->f_namelen = 255;
            return 0;
        }
        case SYS_access:
            return getstat(AT_FDCWD, (void *)a, &st, 0);
        case SYS_faccessat:
        case SYS_faccessat2:
            return getstat(a, (void *)b, &st, nr == SYS_faccessat2 ? d : 0);
        case SYS_getdents64:
            return dents(f, (void *)b, c);
        case SYS_ftruncate:
            return f && f->node ? resize(f->node, b) : -EBADF;
        case SYS_fallocate:
            if (!f || !f->node)
                return -EBADF;
            if (!b && f->node->size < c + d)
                return resize(f->node, c + d);
            return b ? -EOPNOTSUPP : 0;
        case SYS_truncate:
            pathat(AT_FDCWD, a, p);
            n = lookup(p);
            return n ? resize(n, b) : -ENOENT;
        case SYS_fsync:
        case SYS_fdatasync:
            if (!f)
                return -EBADF;
            return node_flush(f->node);
        case SYS_sync:
        case SYS_syncfs:
            return fs_flush();
        case SYS_chdir:
            pathat(AT_FDCWD, a, p);
            n = lookup(p);
            if (!n)
                return -ENOENT;
            if (!S_ISDIR(n->mode))
                return -ENOTDIR;
            strcp(proc->cwd, p, CAP_PATH);
            return 0;
        case SYS_getcwd:
            if (b <= strlen(proc->cwd))
                return -ERANGE;
            strcp((void *)a, proc->cwd, b);
            return strlen(proc->cwd) + 1;
        case SYS_readlink:
            d = c;
            c = b;
            b = a;
            a = AT_FDCWD; /* fall through */
        case SYS_readlinkat: {
            pathat(a, b, p);
            const char *t = link_path(p);
            if (!t)
                return lookup(p) ? -EINVAL : -ENOENT;
            int len = MIN(d, strlen(t));
            memcpy((void *)c, t, len);
            return len;
        }
        case SYS_mkdir:
            c = b;
            b = a;
            a = AT_FDCWD; /* fall through */
        case SYS_mkdirat:
            pathat(a, b, p);
            if (lookup(p))
                return -EEXIST;
            n = make_node(p, S_IFDIR | (c & 0777));
            if (!n)
                return -ENOSPC;
            return node_flush(n);
        case SYS_unlink:
        case SYS_rmdir:
            b = a;
            a = AT_FDCWD; /* fall through */
        case SYS_unlinkat:
            pathat(a, b, p);
            n = lookup(p);
            if (!n)
                return -ENOENT;
            if (n->lba && n->lba < BANK0)
                return -EROFS;
            unlink_node(n);
            return fs_flush();
        case SYS_rename:
            d = b;
            b = a;
            a = c = AT_FDCWD; /* fall through */
        case SYS_renameat:
        case SYS_renameat2:
            pathat(a, b, p);
            pathat(c, d, q);
            n = lookup(p);
            if (!n)
                return -ENOENT;
            if (n->lba && n->lba < BANK0)
                return -EROFS;
            {
                Node *t = lookup(q);
                if (t == n)
                    return 0;
                if (home(q) && !n->permanent && !t && home_count() >= NBANK)
                    return -ENOSPC;
                if (t) {
                    if (nr == SYS_renameat2 && (e & 1))
                        return -EEXIST;
                    if (t->lba && t->lba < BANK0)
                        return -EROFS;
                    unlink_node(t);
                }
                if (n->permanent || home(q))
                    modified = true;
                n->permanent = home(q);
                if (n->permanent && !n->lba)
                    n->dirty = true;
                strcp(n->name, q, CAP_PATH);
                return fs_flush();
            }
        case SYS_chmod:
        case SYS_fchmod:
        case SYS_utimensat:
        case SYS_fchmodat:
            return 0;
        case SYS_getxattr:
        case SYS_fgetxattr:
        case SYS_lgetxattr:
            return -ENODATA;
        default:
            return -ENOSYS;
    }
}
