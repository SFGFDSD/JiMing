/* ELF64 process construction. No host loader or host execution path. */
#include "k.h"
#include <elf.h>

static int load_image(Node *n, u64 base, u64 *entry, u64 *ph, u64 *np, u64 *brk, char *interp) {
    Elf64_Ehdr h;
    Elf64_Phdr p[64];
    if (nread(n, &h, sizeof(h), 0) != sizeof(h) || memcmp(h.e_ident, ELFMAG, 4) ||
        h.e_machine != EM_X86_64 || h.e_phnum > 64 || h.e_phentsize != sizeof(*p))
        return -ENOEXEC;
    if (h.e_type == ET_EXEC)
        base = 0;
    else if (h.e_type != ET_DYN)
        return -ENOEXEC;
    *entry = base + h.e_entry;
    if (np)
        *np = h.e_phnum;
    if (ph)
        *ph = base + h.e_phoff;
    if (nread(n, p, sizeof(*p) * h.e_phnum, h.e_phoff) != sizeof(*p) * h.e_phnum)
        return -ENOEXEC;
    for (int i = 0; i < h.e_phnum; i++) {
        Elf64_Phdr *a = &p[i];
        if (a->p_type == PT_INTERP && interp) {
            if (a->p_filesz >= CAP_PATH)
                return -ENOEXEC;
            nread(n, interp, a->p_filesz, a->p_offset);
            interp[a->p_filesz] = 0;
        }
        if (a->p_type == PT_PHDR && ph)
            *ph = base + a->p_vaddr;
        if (a->p_type != PT_LOAD || !a->p_memsz)
            continue;
        u64 addr = base + a->p_vaddr, lo = DOWN(addr), end = addr + a->p_memsz,
            mid = addr + a->p_filesz;
        if (a->p_filesz > a->p_memsz || !ULIM(lo, UP(end) - lo))
            return -ENOEXEC;
        if (ph && !a->p_offset)
            *ph = lo + h.e_phoff;
        int prot =
            (a->p_flags & PF_R ? 1 : 0) | (a->p_flags & PF_W ? 2 : 0) | (a->p_flags & PF_X ? 4 : 0);
        if (mid > lo && vm_map(lo, mid - lo, prot, MAP_PRIVATE | MAP_FIXED, n, DOWN(a->p_offset)) < 0)
            return -ENOMEM;
        if (end > UP(mid) &&
            vm_map(UP(mid), end - UP(mid), prot, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, NULL, 0) < 0)
            return -ENOMEM;
        if (end > mid && mid % PAGE && (prot & 2))
            memset((void *)mid, 0, UP(mid) - mid);
        if (brk && *brk < UP(end))
            *brk = UP(end);
    }
    return 0;
}

static char strings[131072];
static u64 av[2048], ev[2048];

static int copyvec(char *const *v, u64 *out, int *pos) {
    int count = 0;
    while (v && *v) {
        if (count == 2047)
            return -E2BIG;
        int len = strnlen(*v, 65536) + 1;
        if (len > 65536 || len + *pos > (int)sizeof(strings))
            return -E2BIG;
        out[count++] = *pos;
        memcpy(strings + *pos, *v++, len);
        *pos += len;
    }
    return count;
}

long exec(const char *path, char *const *argv, char *const *env) {
    char name[CAP_PATH];
    int rc = pathof(AT_FDCWD, path, name);
    if (rc)
        return rc;
    Node *n = lookup(name);
    if (!n)
        return -ENOENT;
    int pos = 0, argc = copyvec(argv, av, &pos), endcmd = pos, envc = copyvec(env, ev, &pos);
    if (argc < 0 || envc < 0)
        return -E2BIG;
    if (proc->nthreads != 1)
        return -EAGAIN;
    for (int i = 0; i < NFD; i++)
        if (proc->fds[i].flags & 1)
            fdclose(proc, i);
    if (proc->cr3) {
        as_set(0x10000);
        as_destroy(proc);
    }
    as_init(proc);
    as_set(proc->cr3);
    for (int i = 1; i <= 64; i++)
        if (proc->act[i].fn != 1)
            proc->act[i] = (SigAct){0};
    cur->fs = cur->gs = cur->robust = cur->cleartid = 0;
    cur->alt = (stack_t){.ss_flags = SS_DISABLE};
    memset(cur->fx, 0, sizeof(cur->fx));
    *(u16 *)cur->fx = 0x37f;
    *(u32 *)(cur->fx + 24) = 0x1f80;
    *(u64 *)(cur->fx + 512) = 3;
    strcp(proc->exe, name, CAP_PATH);
    strcp(cur->name, strrchr(name, '/') + 1, sizeof(cur->name));
    proc->cmdlen = MIN(endcmd, 1024);
    memcpy(proc->cmdline, strings, proc->cmdlen);
    logk("exec[%d] %s (%d arguments), %u MiB in use\n", proc->pid, name, argc, info.used_mib);
    char interp[CAP_PATH] = {0};
    u64 entry, ph, np, brk = 0, base = 0, ip;
    rc = load_image(n, 0x555555554000ul, &entry, &ph, &np, &brk, interp);
    if (rc)
        goto fail;
    ip = entry;
    if (*interp) {
        n = lookup(interp);
        if (!n) {
            logk("no interpreter %s\n", interp);
            goto fail;
        }
        base = 0x7ffff7000000ul;
        rc = load_image(n, base, &ip, NULL, NULL, NULL, NULL);
        if (rc)
            goto fail;
    }
    proc->brk = proc->basebrk = brk;
    proc->stack = 0x7ffffff00000ul;
    u64 sp = proc->stack, sz = 16 * 1024 * 1024;
    if (vm_map(sp - sz, sz, 3, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, NULL, 0) < 0)
        goto fail;
    sp -= 16;
    u64 rnd = sp;
    *(u64 *)sp = random64();
    *(u64 *)(sp + 8) = random64();
    sp -= 8;
    memcpy((void *)sp, "x86_64", 7);
    u64 platform = sp;
    sp -= strlen(name) + 1;
    strcp((void *)sp, name, CAP_PATH);
    u64 fn = sp;
    sp -= pos;
    memcpy((void *)sp, strings, pos);
    u64 vals = sp;
    u64 aux[] = {AT_PHDR,   ph,         AT_PHENT,  56,   AT_PHNUM,       np,    AT_PAGESZ,   PAGE,
                 AT_BASE,   base,       AT_FLAGS,  0,    AT_ENTRY,       entry, AT_UID,      1000,
                 AT_EUID,   1000,       AT_GID,    1000, AT_EGID,        1000,  AT_PLATFORM, platform,
                 AT_HWCAP,  0x078bfbff, AT_CLKTCK, 100,  AT_SECURE,      0,     AT_RANDOM,   rnd,
                 AT_HWCAP2, 0,          AT_EXECFN, fn,   AT_MINSIGSTKSZ, 2048,  0,           0};
    sp = (sp - 8 * (argc + envc + 3) - sizeof(aux)) & ~15ul;
    u64 *v = (void *)sp;
    *v++ = argc;
    for (int i = 0; i < argc; i++)
        *v++ = vals + av[i];
    *v++ = 0;
    for (int i = 0; i < envc; i++)
        *v++ = vals + ev[i];
    *v++ = 0;
    memcpy(v, aux, sizeof(aux));
    cur->r = (Frame){.ip = ip, .sp = sp, .flags = 0x202, .cs = 35, .ss = 27};
    for (int i = 0; i < NTASK; i++)
        if (tasks[i].state == VFORK_WAIT && tasks[i].vchild == cur->tid)
            wake(tasks + i, cur->tid);
    return RESTORED;
fail:
    logk("ELF error: %s (%d)\n", name, rc);
    exit_task(127 << 8, 1);
    return -ENOEXEC;
}
