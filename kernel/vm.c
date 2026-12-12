/* Sparse user mappings, demand paging and fork sharing. Units are bytes. */
#include "k.h"
#define PRESENT 1ul
#define RW 2ul
#define USER 4ul
#define WC 8ul
#define NX (1ul << 63)
#define COPY (1ul << 9)
#define DEVICE (1ul << 10)
#define PA(x) ((x) & 0x000ffffffffff000ul)
#define MAXMEM 0xc0000000ul
static u16 refs[MAXMEM / PAGE];
static u32 unused[MAXMEM / PAGE], nfree;
static u64 nbase;
extern char bss_end[];

void memory_init(void) {
    u32 n = *(u32 *)V(0x5000);

    struct PACK region {
        u64 base, len;
        u32 type, attr;
    } *map = V(0x5100);

    u64 start = P(bss_end);
    for (u32 i = 0; i < n; i++)
        if (map[i].type == 1) {
            u64 end = MIN(DOWN(map[i].base + map[i].len), MAXMEM);
            u64 begin = MAX(UP(map[i].base), start);
            for (u64 p = end; p > begin; p -= PAGE)
                unused[nfree++] = p - PAGE;
        }
    nbase = start / PAGE + nfree;
    info.ram_mib = nbase / 256;
    logk("physical: %u MiB, kernel ends at %lx\n", info.ram_mib, start);
    if (nfree < 8192)
        panic("low memory");
}

u64 page(void) {
    if (!nfree)
        panic("physical memory exhausted (%u MiB)", info.ram_mib);
    u64 p = unused[--nfree];
    refs[p / PAGE] = 1;
    info.used_mib = (nbase - nfree) / 256;
    memset(V(p), 0, PAGE);
    return p;
}

void hold(u64 p) {
    if (p >= MAXMEM || !refs[p / PAGE])
        panic("hold %lx", p);
    refs[p / PAGE]++;
}

void drop(u64 p) {
    if (p >= MAXMEM || !refs[p / PAGE])
        panic("drop %lx", p);
    if (!--refs[p / PAGE])
        unused[nfree++] = p;
    info.used_mib = (nbase - nfree) / 256;
}

void *small(void) {
    return V(page());
}

void release(void *p) {
    if (p)
        drop(P(p));
}

void as_init(Proc *p) {
    p->cr3 = page();
    memcpy(V(p->cr3 + 2048), V(0x10800), 2048);
}

static u64 *walk(u64 root, u64 va, int make, u64 *skip) {
    u64 *t = V(root);
    for (int i = 39; i > 12; i -= 9) {
        u64 *e = &t[(va >> i) & 511];
        if (!*e) {
            if (!make) {
                if (skip)
                    *skip = ((va >> i) + 1) << i;
                return NULL;
            }
            *e = page() | 7;
        }
        t = V(PA(*e));
    }
    return &t[(va >> 12) & 511];
}

static void destroy_tables(u64 root, int l) {
    u64 *t = V(root);
    int n = l == 4 ? 256 : 512;
    for (int i = 0; i < n; i++)
        if (t[i]) {
            if (l > 1)
                destroy_tables(PA(t[i]), l - 1);
            else if (!(t[i] & DEVICE))
                drop(PA(t[i]));
        }
    drop(root);
}

void as_destroy(Proc *p) {
    if (p->cr3) {
        destroy_tables(p->cr3, 4);
        p->cr3 = 0;
    }
    for (int i = 0; i < p->narea; i++)
        node_put(p->area[i].node);
    p->narea = 0;
    p->rss = 0;
}

void as_copy(Proc *d, Proc *s) {
    as_init(d);
    d->narea = s->narea;
    d->rss = s->rss;
    memcpy(d->area, s->area, d->narea * sizeof(Area));
    for (int i = 0; i < s->narea; i++) {
        Area *a = s->area + i;
        node_ref(a->node);
        for (u64 va = a->start, next; va < a->end; va = next) {
            next = va + PAGE;
            u64 *e = walk(s->cr3, va, 0, &next);
            if (!e || !*e)
                continue;
            if (!(*e & DEVICE)) {
                hold(PA(*e));
                if (!(a->flags & MAP_SHARED))
                    *e = (*e & ~RW) | COPY;
            }
            *walk(d->cr3, va, 1, NULL) = *e;
        }
    }
    as_set(s->cr3);
}

static int locate(u64 va) {
    int l = 0, r = proc->narea;
    while (l < r) {
        int m = (l + r) / 2;
        if (proc->area[m].end > va)
            r = m;
        else
            l = m + 1;
    }
    return l;
}

Area *area_lookup(u64 va) {
    int i = locate(va);
    return i < proc->narea && proc->area[i].start <= va ? proc->area + i : NULL;
}

static void insert(int i, Area a) {
    Area *v = proc->area;
    memmove(v + i + 1, v + i, (proc->narea - i) * sizeof(Area));
    v[i] = a;
    proc->narea++;
    node_ref(a.node);
}

static void erase(int i) {
    Area *v = proc->area;
    node_put(v[i].node);
    proc->narea--;
    memmove(v + i, v + i + 1, (proc->narea - i) * sizeof(Area));
}

static void split(u64 va) {
    int i = locate(va);
    if (i == proc->narea)
        return;
    Area *a = proc->area + i;
    if (va <= a->start)
        return;
    Area b = *a;
    b.off += va - b.start;
    b.start = va;
    a->end = va;
    insert(i + 1, b);
}

static void merge(int i) {
    while (i >= 0 && i + 1 < proc->narea) {
        Area *a = proc->area + i, *b = a + 1;
        if (a->end != b->start || a->prot != b->prot || a->node != b->node || a->flags != b->flags ||
            (a->node && a->off + a->end - a->start != b->off))
            break;
        a->end = b->end;
        erase(i + 1);
    }
}

static void unmap_pages(u64 lo, u64 hi) {
    for (u64 va = lo, next; va < hi; va = next) {
        next = va + PAGE;
        u64 *e = walk(proc->cr3, va, 0, &next);
        if (e && *e) {
            if (!(*e & DEVICE))
                drop(PA(*e));
            *e = 0;
            proc->rss--;
            invl(va);
        }
    }
}

long vm_clear(u64 va, u64 len) {
    if (!ULIM(va, len) || va % PAGE)
        return -EINVAL;
    unmap_pages(va, va + UP(len));
    return 0;
}

long vm_unmap(u64 va, u64 len) {
    if (!ULIM(va, len) || va % PAGE || !len)
        return -EINVAL;
    u64 hi = va + UP(len);
    if (proc->narea > NVM - 4)
        return -ENOMEM;
    int k = locate(va);
    if (k == proc->narea || proc->area[k].start >= hi)
        return 0;
    unmap_pages(va, hi);
    split(va);
    split(hi);
    k = locate(va);
    while (k < proc->narea && proc->area[k].start < hi)
        erase(k);
    return 0;
}

long vm_map(u64 va, u64 len, int prot, int flags, Node *n, u64 off) {
    if (!len || off % PAGE)
        return -EINVAL;
    if (len >= USEREND || proc->narea > NVM - 6)
        return -ENOMEM;
    len = UP(len);
    Area *v = proc->area;
    if (flags & MAP_FIXED) {
        if (va % PAGE || !ULIM(va, len))
            return -EINVAL;
        int r = vm_unmap(va, len);
        if (r < 0)
            return r;
    } else {
        va = DOWN(va);
        int i = locate(va);
        if (!ULIM(va, len) || (i < proc->narea && v[i].start < va + len)) {
            if (flags & MAP_FIXED_NOREPLACE)
                return -EEXIST;
            u64 end = flags & MAP_32BIT ? 0x80000000ul : 0x700000000000ul;
            for (i = proc->narea - 1; i >= 0; i--) {
                if (v[i].start >= end)
                    continue;
                if (v[i].end <= end && end - v[i].end >= len)
                    break;
                end = v[i].start;
            }
            if (end < len + 0x10000)
                return -ENOMEM;
            va = end - len;
        }
    }
    int k = locate(va);
    flags &= MAP_PRIVATE | MAP_SHARED | MAP_ANONYMOUS;
    bool tmp = (flags & MAP_SHARED) && !n;
    if (tmp)
        n = anonymous(), n->size = len;
    insert(k, (Area){va, va + len, off, n, prot, flags});
    if (tmp)
        node_put(n);
    merge(k);
    merge(k - 1);
    return va;
}

long vm_protect(u64 va, u64 len, int prot) {
    if (!ULIM(va, len) || va % PAGE)
        return -EINVAL;
    if (proc->narea > NVM - 4)
        return -ENOMEM;
    if (!len)
        return 0;
    u64 hi = va + UP(len);
    split(va);
    split(hi);
    int first = locate(va);
    u64 t = va;
    for (int i = first; i < proc->narea && proc->area[i].start < hi; i++) {
        Area *a = proc->area + i;
        if (a->start != t)
            return -ENOMEM;
        t = a->end;
        if (a->prot == (u32)prot)
            continue;
        a->prot = prot;
        for (u64 b = a->start, next; b < a->end; b = next) {
            next = b + PAGE;
            u64 *e = walk(proc->cr3, b, 0, &next);
            if (!e || !*e)
                continue;
            u64 v = *e & ~(RW | PRESENT | NX);
            if (prot)
                v |= PRESENT;
            if (!(prot & PROT_EXEC))
                v |= NX;
            if ((prot & PROT_WRITE) && !(v & COPY))
                v |= RW;
            *e = v;
            invl(b);
        }
    }
    merge(first);
    merge(first - 1);
    return t == hi ? 0 : -ENOMEM;
}

long vm_remap(u64 old, u64 olen, u64 len, u64 fl, u64 dest) {
    Area *a = area_lookup(old);
    olen = UP(olen);
    len = UP(len);
    if (!a || old % PAGE || !len || old + olen > a->end)
        return -EFAULT;
    if (len <= olen && !(fl & MREMAP_FIXED)) {
        if (len < olen)
            vm_unmap(old + len, olen - len);
        return old;
    }
    if (!(fl & MREMAP_FIXED) && a->end == old + olen &&
        (a + 1 >= proc->area + proc->narea || a[1].start >= old + len) && ULIM(old, len)) {
        a->end = old + len;
        return old;
    }
    if (!(fl & MREMAP_MAYMOVE))
        return -ENOMEM;
    long ret = vm_map(fl & MREMAP_FIXED ? dest : 0, len, a->prot,
                      a->flags | (fl & MREMAP_FIXED ? MAP_FIXED : 0), a->node, a->off + old - a->start);
    if (ret < 0)
        return ret;
    for (u64 off = 0; off < MIN(olen, len); off += PAGE) {
        u64 *e = walk(proc->cr3, old + off, 0, NULL);
        if (e && *e) {
            *walk(proc->cr3, ret + off, 1, NULL) = *e;
            *e = 0;
            invl(old + off);
        }
    }
    vm_unmap(old, olen);
    return ret;
}

bool vm_fault(u64 addr, u64 err) {
    if (addr >= USEREND || !proc || !proc->cr3)
        return false;
    u64 va = DOWN(addr);
    Area *a = area_lookup(va);
    if (!a || !a->prot || ((err & 2) && !(a->prot & PROT_WRITE)) ||
        ((err & 16) && !(a->prot & PROT_EXEC)))
        return false;
    u64 *e = walk(proc->cr3, va, 1, NULL);
    if (!*e) {
        u64 v = USER | PRESENT | (a->prot & PROT_EXEC ? 0 : NX);
        u64 off = a->off + va - a->start;
        if (a->node && a->node->pathlink == SCREEN) {
            if (off >= UP((u64)info.height * info.pitch))
                return false;
            v |= DEVICE | WC | (phys_screen() + off);
        } else if (a->node) {
            if (off >= UP(a->node->size))
                return false;
            u64 pg = node_page(a->node, off);
            if (!pg)
                return false;
            hold(pg);
            v |= pg;
            if (a->flags & MAP_PRIVATE)
                v |= COPY;
        } else
            v |= page();
        if ((a->prot & PROT_WRITE) && !(v & COPY))
            v |= RW;
        *e = v;
        proc->rss++;
    } else if (!(err & 2) || !(*e & COPY))
        return false;
    if ((err & 2) && (*e & COPY)) {
        u64 old = PA(*e), p = old;
        if (refs[old / PAGE] > 1) {
            p = page();
            memcpy(V(p), V(old), 4096);
            drop(old);
        }
        *e = (*e & ~(COPY | PA(*e))) | p | RW;
    }
    invl(va);
    return true;
}
