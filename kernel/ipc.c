/* Local pipes, credentialled sockets and descriptor passing (Wayland and
 * WebKit IPC), wait sets, monotonic timers and counters. */
#include "k.h"
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/epoll.h>
#include <sys/time.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <sys/select.h>
#define QMAX (1024 * 1024)
#define MAXPASS 128
#define MAXIOV 1024

struct chunk {
    struct chunk *next;
    u8 bytes[PAGE - 8];
};

typedef struct msg {
    struct msg *next;
    struct chunk *data;
    u32 start, size, nfds, pid;
    File *rights[MAXPASS];
} Msg;

typedef struct local {
    struct local *peer;
    File *owner;
    int type, pid, total, count, listening, closed, passcred;
    struct sockaddr_un name;
    u32 len;
    int nconn;
    File *accept[32];
    Msg *head, *tail;
} Local;

static Local *bound[128];

static void dispose(Msg *m) {
    while (m->data) {
        struct chunk *d = m->data;
        m->data = d->next;
        release(d);
    }
    for (u32 i = 0; i < m->nfds; i++)
        file_put(m->rights[i]);
    release(m);
}

static File *local_fd(int kind, int type, int flags) {
    File *f = file_new(kind, flags);
    if (!f)
        return f;
    Local *l = f->priv = small();
    l->type = type;
    l->owner = f;
    l->pid = proc->pid;
    return f;
}

static void pair(File *a, File *b) {
    Local *x = a->priv, *y = b->priv;
    x->peer = y;
    y->peer = x;
    notify();
}

static void upair(int *p, int type, int fl, int pipe) {
    File *a = local_fd(pipe ? PIPE_IN : LOCAL, type, fl),
         *b = local_fd(pipe ? PIPE_OUT : LOCAL, type, fl);
    pair(a, b);
    p[0] = install(a, fl & O_CLOEXEC);
    p[1] = install(b, fl & O_CLOEXEC);
}

static long unix_name(Local *l, int op, struct sockaddr_un *a, u32 n) {
    if (n < 3 || n > sizeof(*a))
        return -EINVAL;
    if (a->sun_path[0])
        n = 2 + strnlen(a->sun_path, n - 2);
    int slot = -1;
    Local *server = NULL;
    for (int i = 0; i < 128; i++) {
        Local *x = bound[i];
        if (x) {
            if (x->len == n && !memcmp(&x->name, a, n))
                server = x;
        } else
            slot = i;
    }
    if (op == SYS_bind) {
        if (server)
            return -EADDRINUSE;
        if (slot < 0)
            return -ENOMEM;
        bound[slot] = l;
        memcpy(&l->name, a, n);
        l->len = n;
        return 0;
    }
    if (!server || !server->listening)
        return a->sun_path[0] ? -ENOENT : -ECONNREFUSED;
    if (server->nconn >= 32)
        return -EAGAIN;
    File *f = local_fd(LOCAL, server->type, 0);
    if (!f)
        return -ENFILE;
    Local *x = f->priv;
    x->pid = server->pid;
    x->name = server->name;
    x->len = server->len;
    server->accept[server->nconn++] = f;
    pair(l->owner, f);
    return 0;
}

void io_free(File *f) {
    if (f->kind == INET) {
        net_free(f);
        return;
    }
    if (f->kind == LOCAL || f->kind == PIPE_IN || f->kind == PIPE_OUT) {
        Local *l = f->priv;
        for (int i = 0; i < 128; i++)
            if (bound[i] == l)
                bound[i] = NULL;
        if (l->peer) {
            l->peer->peer = NULL;
            l->peer->closed = 3;
        }
        for (int i = 0; i < l->nconn; i++)
            file_put(l->accept[i]);
        while (l->head) {
            Msg *m = l->head;
            l->head = m->next;
            dispose(m);
        }
    }
    release(f->priv);
    f->priv = NULL;
    notify();
}

static long totals(struct msghdr *h) {
    if (h->msg_iovlen > MAXIOV)
        return -EMSGSIZE;
    u64 n = 0;
    for (u32 i = 0; i < h->msg_iovlen; i++) {
        struct iovec v = h->msg_iov[i];
        if (v.iov_len && !ULIM(v.iov_base, v.iov_len))
            return -EFAULT;
        n += v.iov_len;
        if (n > 0x7fffffff)
            return -EMSGSIZE;
    }
    return n;
}

static long send_local(Local *l, struct msghdr *h, int flags) {
    Local *q = l->peer;
    if (!q || l->closed & 2)
        return -EPIPE;
    long bytes = totals(h);
    if (bytes <= 0)
        return bytes;
    if (q->total >= QMAX || q->count >= 512)
        return -EAGAIN;
    if (bytes > 8 * QMAX)
        return -EMSGSIZE;
    Msg *m = small();
    m->pid = proc->pid;
    if (h->msg_control && h->msg_controllen >= sizeof(struct cmsghdr)) {
        struct cmsghdr *c = h->msg_control;
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            if (c->cmsg_len < 16 || c->cmsg_len > h->msg_controllen || c->cmsg_len > 16 + 4 * MAXPASS) {
                dispose(m);
                return -EINVAL;
            }
            int *v = (void *)CMSG_DATA(c);
            for (int i = 0; i < (int)(c->cmsg_len - 16) / 4; i++) {
                File *f = fd(v[i]);
                if (!f) {
                    dispose(m);
                    return -EBADF;
                }
                f->refs++;
                m->rights[m->nfds++] = f;
            }
        }
    }
    struct chunk **at = &m->data, *d = NULL;
    u32 off = 0;
    for (u32 i = 0; i < h->msg_iovlen; i++) {
        struct iovec v = h->msg_iov[i];
        while (v.iov_len) {
            if (!d || off == sizeof(d->bytes)) {
                d = *at = small();
                off = 0;
                at = &d->next;
            }
            u32 n = MIN(v.iov_len, sizeof(d->bytes) - off);
            memcpy(d->bytes + off, v.iov_base, n);
            v.iov_base += n;
            v.iov_len -= n;
            off += n;
        }
    }
    m->size = bytes;
    if (q->tail)
        q->tail->next = m;
    else
        q->head = m;
    q->tail = m;
    q->total += bytes;
    q->count++;
    notify();
    return bytes;
}

static long recv_local(Local *l, struct msghdr *h, int flags) {
    if (!l->head)
        return l->closed & 1 || !l->peer ? 0 : -EAGAIN;
    long total = totals(h);
    if (total <= 0)
        return total;
    int peek = flags & MSG_PEEK;
    Msg *m = l->head;
    u32 len = MIN((u32)total, m->size - m->start), done = 0;
    unsigned off = m->start;
    struct chunk *d = m->data;
    while (off >= sizeof(d->bytes)) {
        d = d->next;
        off -= sizeof(d->bytes);
    }
    for (u32 i = 0; i < h->msg_iovlen && done < len; i++) {
        struct iovec v = h->msg_iov[i];
        while (done < len && v.iov_len) {
            if (off == sizeof(d->bytes)) {
                d = d->next;
                off = 0;
            }
            u32 n = MIN(MIN(v.iov_len, sizeof(d->bytes) - off), (u64)len - done);
            memcpy(v.iov_base, d->bytes + off, n);
            v.iov_len -= n;
            v.iov_base += n;
            done += n;
            off += n;
        }
    }
    h->msg_flags = flags & MSG_CMSG_CLOEXEC;
    h->msg_namelen = 0;
    u64 space = h->msg_controllen;
    h->msg_controllen = 0;
    if (m->nfds && !m->start) {
        unsigned n = space >= 20 ? MIN((space - 16) / 4, (u64)m->nfds) : 0;
        if (n && h->msg_control) {
            struct cmsghdr *c = h->msg_control;
            *c = (struct cmsghdr){CMSG_LEN(n * 4), SOL_SOCKET, SCM_RIGHTS};
            int *v = (void *)CMSG_DATA(c);
            for (unsigned i = 0; i < n; i++)
                v[i] = fdnew(m->rights[i], 0, flags & MSG_CMSG_CLOEXEC);
            h->msg_controllen = MIN(space, CMSG_SPACE(n * 4));
        }
        if (n < m->nfds)
            h->msg_flags |= MSG_CTRUNC;
    } else if (l->passcred && space >= CMSG_SPACE(sizeof(struct ucred)) && h->msg_control) {
        struct cmsghdr *c = h->msg_control;
        *c = (struct cmsghdr){CMSG_LEN(sizeof(struct ucred)), SOL_SOCKET, SCM_CREDENTIALS};
        *(struct ucred *)CMSG_DATA(c) = (struct ucred){m->pid, 1000, 1000};
        h->msg_controllen = CMSG_SPACE(sizeof(struct ucred));
    }
    if (!peek) {
        m->start += done;
        l->total -= done;
        if (m->start == m->size || l->type != SOCK_STREAM) {
            l->total -= m->size - m->start;
            if (m->start != m->size)
                h->msg_flags |= MSG_TRUNC;
            l->head = m->next;
            if (!l->head)
                l->tail = NULL;
            l->count--;
            dispose(m);
        }
        notify();
    }
    return done;
}

static int poll_local(Local *l) {
    if (l->listening)
        return l->nconn ? POLLIN : 0;
    int r = 0;
    if (l->head || l->closed & 1)
        r |= POLLIN;
    if (!l->peer)
        r |= POLLHUP | POLLIN | POLLOUT | POLLRDHUP;
    else if (l->peer->total < QMAX && l->peer->count < 512)
        r |= POLLOUT;
    return r;
}

static long ctl_socket(File *f, int nr, u64 b, u64 c, u64 d, u64 e) {
    if (!f)
        return -EBADF;
    if (f->kind == INET)
        return net_op(f, nr, b, c, d, e);
    if (f->kind != LOCAL)
        return -ENOTSOCK;
    Local *l = f->priv;
    switch (nr) {
        case SYS_bind:
        case SYS_connect:
            return unix_name(l, nr, (void *)b, c);
        case SYS_listen:
            l->listening = 1;
            return 0;
        case SYS_accept:
        case SYS_accept4: {
            if (!l->nconn)
                return f->flags & O_NONBLOCK ? -EAGAIN : block(IO_WAIT, 0);
            File *x = l->accept[0];
            memmove(l->accept, l->accept + 1, (--l->nconn) * sizeof(x));
            if (c)
                *(u32 *)c = 0;
            if (nr == SYS_accept4)
                x->flags |= d & O_NONBLOCK;
            return install(x, nr == SYS_accept4 && (d & O_CLOEXEC));
        }
        case SYS_getsockname:
        case SYS_getpeername: {
            if (nr == SYS_getpeername)
                l = l->peer;
            if (!l)
                return -ENOTCONN;
            struct sockaddr_un out = l->name;
            out.sun_family = AF_UNIX;
            u32 m = MAX(2u, l->len);
            memcpy((void *)b, &out, MIN(m, *(u32 *)c));
            *(u32 *)c = m;
            return 0;
        }
        case SYS_setsockopt:
            if (c == SO_PASSCRED)
                l->passcred = *(int *)d;
            return 0;
        case SYS_getsockopt: {
            u32 *len = (void *)e;
            if (c == SO_PEERCRED && *len >= sizeof(struct ucred)) {
                *(struct ucred *)d = (struct ucred){l->peer ? l->peer->pid : 0, 1000, 1000};
                *len = sizeof(struct ucred);
                return 0;
            }
            if (*len < 4)
                return -EINVAL;
            *len = 4;
            *(int *)d = c == SO_TYPE                       ? l->type
                        : c == SO_SNDBUF || c == SO_RCVBUF ? QMAX
                        : c == SO_DOMAIN                   ? AF_UNIX
                                                           : 0;
            return 0;
        }
        case SYS_shutdown:
            if (b != SHUT_WR) {
                l->closed |= 1;
                if (l->peer)
                    l->peer->closed |= 2;
            }
            if (b != SHUT_RD) {
                l->closed |= 2;
                if (l->peer)
                    l->peer->closed |= 1;
            }
            notify();
            return 0;
        default:
            return -EINVAL;
    }
}

struct epitem {
    int num;
    File *file;
    struct epoll_event ev;
    u32 was;
};

struct ep {
    struct epitem table[120];
};

static int poll_ep(File *f, struct epoll_event *out, int max, int depth);

int readiness(File *f) {
    if (!f)
        return POLLNVAL;
    switch (f->kind) {
        case PIPE_IN:
        case PIPE_OUT:
        case LOCAL:
            return poll_local(f->priv);
        case EVENT:
            return POLLOUT | (f->off ? POLLIN : 0);
        case TIMER:
            return f->off && now() >= f->off ? POLLIN : 0;
        case SIGFD:
            return (cur->pending & f->off) ? POLLIN : 0;
        case PIDFD:
            for (int i = 0; i < NPROC; i++)
                if (procs[i].pid == f->off && !procs[i].dead)
                    return 0;
            return POLLIN;
        case INET:
            return net_ready(f);
        case INOTIFY:
            return 0;
        case EPOLL:
            return poll_ep(f, NULL, 1, 1) ? POLLIN : 0;
        default:
            return dev_ready(f->kind);
    }
}

long ioread(File *f, void *p, u64 n, int flags) {
    struct iovec iov = {p, n};
    struct msghdr h = {.msg_iov = &iov, .msg_iovlen = 1};
    switch (f->kind) {
        case LOCAL:
        case PIPE_IN:
            return recv_local(f->priv, &h, flags);
        case EVENT:
            if (n < 8)
                return -EINVAL;
            if (!f->off)
                return -EAGAIN;
            *(u64 *)p = f->aux ? 1 : f->off;
            f->off -= *(u64 *)p;
            notify();
            return 8;
        case TIMER:
            if (n < 8)
                return -EINVAL;
            if (!f->off || now() < f->off)
                return -EAGAIN;
            *(u64 *)p = f->aux ? 1 + (now() - f->off) / f->aux : 1;
            f->off = f->aux ? f->off + *(u64 *)p * f->aux : 0;
            return 8;
        case INET:
            return net_io(f, p, n, 0, flags, NULL, NULL);
        case INOTIFY:
            return -EAGAIN;
        case SIGFD: {
            u64 bits = cur->pending & f->off;
            if (!bits)
                return -EAGAIN;
            if (n < 128)
                return -EINVAL;
            int sig = 1 + __builtin_ctzl(bits);
            memset(p, 0, 128);
            *(int *)p = sig;
            cur->pending &= ~(1ul << (sig - 1));
            return 128;
        }
        default:
            return -EBADF;
    }
}

long iowrite(File *f, const void *p, u64 n, int flags) {
    struct iovec iov = {(void *)p, n};
    struct msghdr h = {.msg_iov = &iov, .msg_iovlen = 1};
    switch (f->kind) {
        case LOCAL:
        case PIPE_OUT:
            return send_local(f->priv, &h, flags);
        case EVENT:
            if (n < 8)
                return -EINVAL;
            f->off += *(u64 *)p;
            notify();
            return 8;
        case INET:
            return net_io(f, (void *)p, n, 1, flags, NULL, NULL);
        default:
            return -EBADF;
    }
}

static long sendrecv(File *f, struct msghdr *h, int out, int flags) {
    if (!f)
        return -EBADF;
    long rc;
    if (f->kind == LOCAL)
        rc = out ? send_local(f->priv, h, flags) : recv_local(f->priv, h, flags);
    else if (f->kind == INET) {
        rc = 0;
        if (!out)
            h->msg_flags = h->msg_controllen = 0;
        for (int i = 0; i < (int)h->msg_iovlen; i++) {
            struct iovec *v = h->msg_iov + i;
            if (!v->iov_len)
                continue;
            long k = net_io(f, v->iov_base, v->iov_len, out, flags, h->msg_name, &h->msg_namelen);
            if (k < 0) {
                if (!rc)
                    rc = k;
                break;
            }
            rc += k;
            if (k < (long)v->iov_len)
                break;
        }
    } else
        return -ENOTSOCK;
    return rc == -EAGAIN && !(flags & MSG_DONTWAIT) && !(f->flags & O_NONBLOCK) ? block(IO_WAIT, 0)
                                                                                : rc;
}

static int ep_ctl(File *f, int op, int n, struct epoll_event *ev) {
    if (!f || f->kind != EPOLL || !fd(n))
        return -EBADF;
    struct ep *ep = f->priv;
    struct epitem *item = NULL;
    for (int i = 0; i < 120; i++) {
        struct epitem *x = ep->table + i;
        if (!x->file || fd(x->num) != x->file) {
            item = x;
            continue;
        }
        if (x->num != n)
            continue;
        if (op == EPOLL_CTL_ADD)
            return -EEXIST;
        if (op == EPOLL_CTL_DEL)
            x->file = NULL;
        else {
            x->ev = *ev;
            x->was = 0;
        }
        notify();
        return 0;
    }
    if (op != EPOLL_CTL_ADD)
        return -ENOENT;
    if (!item)
        return -ENOSPC;
    *item = (struct epitem){n, fd(n), *ev, 0};
    notify();
    return 0;
}

static int poll_ep(File *f, struct epoll_event *out, int max, int depth) {
    if (depth > 4)
        return 0;
    struct ep *ep = f->priv;
    int cnt = 0;
    for (int i = 0; i < 120 && cnt < max; i++) {
        struct epitem *x = ep->table + i;
        if (!x->file)
            continue;
        if (fd(x->num) != x->file) {
            x->file = NULL;
            continue;
        }
        u32 bits = x->file->kind == EPOLL ? (poll_ep(x->file, NULL, 1, depth + 1) ? POLLIN : 0)
                                          : readiness(x->file);
        bits &= x->ev.events | EPOLLERR | EPOLLHUP;
        u32 ready = bits;
        if (x->ev.events & EPOLLET)
            ready &= ~x->was;
        if (out)
            x->was = bits;
        if (ready) {
            if (out) {
                out[cnt] = x->ev;
                out[cnt].events = ready;
                if (x->ev.events & EPOLLONESHOT)
                    x->ev.events = 0;
            }
            cnt++;
        }
    }
    return cnt;
}

static u64 interval(int m) {
    return m < 0 ? ~0ul : (u64)m * MS;
}

static long wait_io(int n, u64 time) {
    if (n || !time || expired())
        return n;
    return block(IO_WAIT, time == ~0ul ? 0 : now() + time);
}

static long wait_poll(struct pollfd *p, int n, u64 time) {
    if (n > NFD || n < 0)
        return -EINVAL;
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        int re = p[i].fd < 0 ? 0 : readiness(fd(p[i].fd));
        p[i].revents = re & (p[i].events | POLLERR | POLLHUP | POLLNVAL);
        if (p[i].revents)
            cnt++;
    }
    return wait_io(cnt, time);
}

static long wait_select(int n, fd_set *in, fd_set *out, fd_set *er, u64 time) {
    if (n < 0 || n > NFD)
        return -EINVAL;
    fd_set set[3] = {0}, *ptr[] = {in, out, er};
    int mask[] = {POLLIN | POLLHUP | POLLERR, POLLOUT | POLLERR, POLLPRI}, cnt = 0;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < 3; j++)
            if (ptr[j] && FD_ISSET(i, ptr[j])) {
                int r = readiness(fd(i));
                if (r & POLLNVAL)
                    return -EBADF;
                if (r & mask[j]) {
                    FD_SET(i, &set[j]);
                    cnt++;
                }
            }
    long rc = wait_io(cnt, time);
    if (rc >= 0)
        for (int j = 0; j < 3; j++)
            if (ptr[j])
                memcpy(ptr[j], &set[j], ((n + 63) / 64) * 8);
    return rc;
}

static void oldtimer(File *f, struct itimerspec *s) {
    if (!s)
        return;
    u64 t = now();
    tots(f->off > t ? f->off - t : 0, &s->it_value);
    tots(f->aux, &s->it_interval);
}

long async_call(int nr, u64 a, u64 b, u64 c, u64 d, u64 e, u64 g) {
    File *f = fd(a);
    switch (nr) {
        case SYS_pipe:
        case SYS_pipe2:
            upair((void *)a, SOCK_STREAM, nr == SYS_pipe2 ? b : 0, 1);
            return 0;
        case SYS_socketpair:
            if (a != AF_UNIX)
                return -EAFNOSUPPORT;
            upair((void *)d, b & 15, b & ~15, 0);
            return 0;
        case SYS_socket:
            if (a == AF_UNIX)
                return install(local_fd(LOCAL, b & 15, b & ~15), b & O_CLOEXEC);
            return net_socket(a, b, c);
        case SYS_bind:
        case SYS_connect:
        case SYS_listen:
        case SYS_accept:
        case SYS_accept4:
        case SYS_getsockname:
        case SYS_getpeername:
        case SYS_getsockopt:
        case SYS_setsockopt:
        case SYS_shutdown:
            return ctl_socket(f, nr, b, c, d, e);
        case SYS_sendto:
        case SYS_recvfrom: {
            struct iovec io = {(void *)b, c};
            struct msghdr h = {.msg_iov = &io,
                               .msg_iovlen = 1,
                               .msg_name = (void *)e,
                               .msg_namelen = nr == SYS_sendto ? g
                                              : g              ? *(u32 *)g
                                                               : 0};
            long r = sendrecv(f, &h, nr == SYS_sendto, d);
            if (nr == SYS_recvfrom && r >= 0 && g)
                *(u32 *)g = h.msg_namelen;
            return r;
        }
        case SYS_recvmsg:
        case SYS_sendmsg:
            return sendrecv(f, (void *)b, nr == SYS_sendmsg, c);
        case SYS_sendmmsg:
        case SYS_recvmmsg: {
            struct mmsghdr *v = (void *)b;
            int n = 0;
            for (; n < (int)c; n++) {
                long k = sendrecv(f, &v[n].msg_hdr, nr == SYS_sendmmsg, d | (n ? MSG_DONTWAIT : 0));
                if (k < 0)
                    return n ? n : k;
                v[n].msg_len = k;
            }
            return n;
        }
        case SYS_poll:
            return wait_poll((void *)a, b, interval(c));
        case SYS_ppoll:
            return wait_poll((void *)a, b, c ? ns((void *)c) : ~0ul);
        case SYS_pselect6:
            return wait_select(a, (void *)b, (void *)c, (void *)d, e ? ns((void *)e) : ~0ul);
        case SYS_select: {
            struct timeval *t = (void *)e;
            return wait_select(a, (void *)b, (void *)c, (void *)d,
                               t ? t->tv_sec * NS + t->tv_usec * 1000 : ~0ul);
        }
        case SYS_eventfd:
        case SYS_eventfd2:
            if (nr == SYS_eventfd)
                b = 0;
            f = file_new(EVENT, b);
            if (!f)
                return -ENFILE;
            f->off = a;
            f->aux = b & EFD_SEMAPHORE;
            return install(f, b & O_CLOEXEC);
        case SYS_timerfd_create:
            f = file_new(TIMER, b);
            if (!f)
                return -ENFILE;
            f->flags |= a << 24;
            return install(f, b & O_CLOEXEC);
        case SYS_timerfd_gettime:
            if (!f || f->kind != TIMER)
                return -EBADF;
            oldtimer(f, (void *)b);
            return 0;
        case SYS_timerfd_settime: {
            if (!f || f->kind != TIMER)
                return -EBADF;
            struct itimerspec *s = (void *)c;
            oldtimer(f, (void *)d);
            f->aux = ns(&s->it_interval);
            u64 t = ns(&s->it_value);
            if (t) {
                if (b & 1) {
                    u64 z = clk(f->flags >> 24);
                    t = t > z ? t - z : 1;
                }
                t += now();
            }
            f->off = t;
            notify();
            return 0;
        }
        case SYS_epoll_create:
        case SYS_epoll_create1:
            f = file_new(EPOLL, 0);
            if (!f)
                return -ENFILE;
            f->priv = small();
            return install(f, nr == SYS_epoll_create1 && (a & O_CLOEXEC));
        case SYS_epoll_ctl:
            return ep_ctl(f, b, c, (void *)d);
        case SYS_epoll_wait:
        case SYS_epoll_pwait:
        case SYS_epoll_pwait2:
            if (!f || f->kind != EPOLL)
                return -EBADF;
            return wait_io(poll_ep(f, (void *)b, c, 0),
                           nr == SYS_epoll_pwait2 ? (d ? ns((void *)d) : ~0ul) : interval(d));
        case SYS_inotify_init:
        case SYS_inotify_init1:
            return install(file_new(INOTIFY, a), a & O_CLOEXEC);
        case SYS_inotify_add_watch:
            return -ENOENT;
        case SYS_inotify_rm_watch:
            return 0;
        case SYS_signalfd:
        case SYS_signalfd4:
            if ((int)a != -1) {
                if (!f)
                    return -EBADF;
                f->off = *(u64 *)b;
                return a;
            }
            f = file_new(SIGFD, d);
            if (!f)
                return -ENFILE;
            f->off = *(u64 *)b;
            return install(f, d & O_CLOEXEC);
        case SYS_pidfd_open:
            f = file_new(PIDFD, 0);
            if (!f)
                return -ENFILE;
            f->off = a;
            return install(f, 1);
        default:
            return -ENOSYS;
    }
}
