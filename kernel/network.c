/* Intel 82540EM driver. lwIP is used for IP, TCP state and congestion control.
 * POSIX socket semantics, queues, clocks and the PCI/DMA path are native. */
#include "k.h"
#include <sys/syscall.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#undef TCP_MSS
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "lwip/netif.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/etharp.h"
#include "netif/ethernet.h"

struct PACK desc {
    u64 addr;
    u16 len;
    u8 cso, cmd;
    volatile u8 stat;
    u8 css;
    u16 special;
};
static struct desc rx[256] ALIGNED(4096), tx[64] ALIGNED(4096);
static volatile u32 *nic;
static int rt, tt;
static struct netif net;
static u64 next_link, dhcp_end;
static bool carrier;

u32 sys_now(void) {
    return now() / MS;
}

#define REG(x) nic[(x) / 4]

static err_t sendframe(struct netif *n, struct pbuf *p) {
    if (p->tot_len > 2048)
        return ERR_BUF;
    struct desc *d = tx + tt;
    if (!(d->stat & 1))
        return ERR_MEM;
    pbuf_copy_partial(p, V(d->addr), p->tot_len, 0);
    d->len = p->tot_len;
    d->cmd = 11;
    d->stat = 0;
    __asm__ volatile("mfence" ::: "memory");
    tt = (tt + 1) % 64;
    REG(0x3818) = tt;
    info.tx++;
    return ERR_OK;
}

static err_t ready(struct netif *n) {
    n->name[0] = 'j';
    n->name[1] = 'm';
    n->hwaddr_len = 6;
    n->mtu = 1500;
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    u32 lo = REG(0x5400), hi = REG(0x5404);
    memcpy(n->hwaddr, &lo, 4);
    memcpy(n->hwaddr + 4, &hi, 2);
    n->output = etharp_output;
    n->linkoutput = sendframe;
    logk("E1000 addr=%08x:%04x link=%d\n", lo, hi & 65535, !!(REG(8) & 2));
    return ERR_OK;
}

static void config(struct netif *n) {
    if (!n->ip_addr.addr)
        return;
    if (dhcp_end)
        logk("DHCP lease accepted\n");
    dhcp_end = 0;
    info.ip = n->ip_addr.addr;
    info.gateway = n->gw.addr;
    info.link = 1;
    info.dns = dns_getserver(0)->addr;
    if (!info.dns)
        info.dns = 0x0302000a;
    logk("IPv4 %x via %x, DNS %x\n", info.ip, info.gateway, info.dns);
    Node *r = lookup("/etc/resolv.conf");
    if (r && r->lba == 0) {
        char b[128];
        const u8 *v = (const u8 *)&info.dns;
        int k =
            fmt(b, sizeof(b), "nameserver %u.%u.%u.%u\noptions timeout:3 attempts:2 single-request\n",
                v[0], v[1], v[2], v[3]);
        resize(r, 0);
        nwrite(r, b, k, 0);
    }
    notify();
}

void net_init(void) {
    u32 dev = pci_find(0x8086, 0x100e);
    if (!dev)
        dev = pci_find(0x8086, 0x100f);
    if (!dev) {
        logk("No 82540EM adapter\n");
        return;
    }
    pci_wr(dev, 4, (pci_rd(dev, 4) & 65535) | 6);
    nic = V(pci_rd(dev, 16) & ~15);
    REG(0xd8) = 0xffffffff;
    REG(0) |= 0x40;
    REG(0x100) = 0;
    REG(0x400) = 0;
    for (int i = 0; i < 256; i++)
        rx[i].addr = page();
    for (int i = 0; i < 64; i++) {
        tx[i].addr = page();
        tx[i].stat = 1;
    }
    REG(0x2800) = P(rx);
    REG(0x2804) = 0;
    REG(0x2808) = sizeof(rx);
    REG(0x2810) = 0;
    REG(0x2818) = 255;
    REG(0x3800) = P(tx);
    REG(0x3804) = 0;
    REG(0x3808) = sizeof(tx);
    REG(0x3810) = 0;
    REG(0x3818) = 0;
    REG(0x410) = 0x0060200a;
    REG(0x400) = 2 | 8 | (15 << 4) | (64 << 12);
    REG(0x100) = 2 | (1 << 15) | (1 << 26);
    lwip_init();
    netif_add(&net, NULL, NULL, NULL, NULL, ready, ethernet_input);
    netif_set_default(&net);
    netif_set_status_callback(&net, config);
    netif_set_up(&net);
    if (!lookup("/etc/resolv.conf"))
        make_node("/etc/resolv.conf", S_IFREG | 0644);
    next_link = now() + 500 * MS;
}

void net_poll(void) {
    if (!nic)
        return;
    for (int i = 0; i < 192; i++) {
        struct desc *d = rx + rt;
        if (!(d->stat & 1))
            break;
        __asm__ volatile("lfence" ::: "memory");
        if (d->len >= 14 && d->len <= 2048) {
            struct pbuf *p = pbuf_alloc(PBUF_RAW, d->len, PBUF_POOL);
            if (p) {
                pbuf_take(p, V(d->addr), d->len);
                if (net.input(p, &net))
                    pbuf_free(p);
                info.rx++;
            }
        }
        d->stat = 0;
        __asm__ volatile("mfence" ::: "memory");
        REG(0x2818) = rt;
        rt = (rt + 1) & 255;
    }
    /* VBox can delay link-up by seconds, especially without the firmware logo.
     * Do not consume the DHCP timeout before the cable is actually live. */
    u64 time = now();
    if (time >= next_link) {
        next_link = time + 150 * MS;
        bool up = !!(REG(8) & 2);
        if (up != carrier) {
            carrier = up;
            if (up) {
                netif_set_link_up(&net);
                dhcp_end = time + 2100 * MS;
                logk("DHCP discover on jm0\n");
                dhcp_start(&net);
            } else {
                logk("jm0: link down\n");
                dhcp_end = 0;
                dhcp_stop(&net);
                netif_set_link_down(&net);
                netif_set_addr(&net, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4);
                info.ip = info.link = info.gateway = info.dns = 0;
                notify();
            }
        }
    }
    sys_check_timeouts();
    netif_poll(&net);
    if (!info.ip && dhcp_end && now() > dhcp_end) {
        dhcp_end = 0;
        dhcp_stop(&net);
        ip4_addr_t ip, mask, gw;
        IP4_ADDR(&ip, 10, 0, 2, 15);
        IP4_ADDR(&mask, 255, 255, 255, 0);
        IP4_ADDR(&gw, 10, 0, 2, 2);
        logk("DHCP timeout, NAT fallback\n");
        netif_set_addr(&net, &ip, &mask, &gw);
    }
}

struct packet {
    struct packet *next;
    struct pbuf *p;
    int used;
    struct sockaddr_in from;
};

typedef struct sock {
    int type, connecting, connected, err, eof, nrx;
    struct tcp_pcb *t;
    struct udp_pcb *u;
    struct packet *head, *tail;
    struct sockaddr_in peer;
} Sock;

static int iperr(err_t e) {
    switch (e) {
        case ERR_MEM:
        case ERR_BUF:
            return EAGAIN;
        case ERR_CONN:
            return ENOTCONN;
        case ERR_RST:
            return ECONNRESET;
        case ERR_RTE:
            return ENETUNREACH;
        case ERR_ABRT:
        case ERR_TIMEOUT:
            return ETIMEDOUT;
        case ERR_USE:
            return EADDRINUSE;
        default:
            return EIO;
    }
}

static err_t queue(Sock *s, struct pbuf *p, const ip_addr_t *src, u16 port) {
    if (!p) {
        s->eof = 1;
        notify();
        return 0;
    }
    struct packet *m = small();
    m->p = p;
    if (src)
        m->from = (struct sockaddr_in){
            .sin_family = AF_INET, .sin_port = lwip_htons(port), .sin_addr.s_addr = src->addr};
    if (s->tail)
        s->tail->next = m;
    else
        s->head = m;
    s->tail = m;
    s->nrx++;
    notify();
    return 0;
}

static void dequeue(Sock *s) {
    struct packet *m = s->head;
    s->head = m->next;
    if (!s->head)
        s->tail = NULL;
    pbuf_free(m->p);
    release(m);
    s->nrx--;
}

static err_t t_recv(void *v, struct tcp_pcb *t, struct pbuf *p, err_t e) {
    return queue(v, p, NULL, 0);
}

static void u_recv(void *v, struct udp_pcb *u, struct pbuf *p, const ip_addr_t *a, u16_t port) {
    Sock *s = v;
    if (s->nrx >= 64) {
        pbuf_free(p);
        return;
    }
    queue(s, p, a, port);
}

static void t_error(void *v, err_t e) {
    Sock *s = v;
    s->t = NULL;
    s->err = s->connecting ? ECONNREFUSED : iperr(e);
    s->connecting = 0;
    s->eof = 1;
    notify();
}

static err_t t_conn(void *v, struct tcp_pcb *t, err_t e) {
    Sock *s = v;
    s->connecting = 0;
    s->connected = 1;
    notify();
    return ERR_OK;
}

static err_t t_sent(void *v, struct tcp_pcb *t, u16_t len) {
    notify();
    return 0;
}

long net_socket(int fam, int type, int proto) {
    if (fam != AF_INET)
        return -EAFNOSUPPORT;
    if (!nic)
        return -ENETDOWN;
    int k = type & 15;
    if (k != SOCK_STREAM && k != SOCK_DGRAM)
        return -EPROTONOSUPPORT;
    File *f = file_new(INET, (type & O_NONBLOCK) | O_RDWR);
    if (!f)
        return -EMFILE;
    Sock *s = f->priv = small();
    s->type = k;
    if (k == SOCK_STREAM) {
        s->t = tcp_new();
        if (s->t) {
            tcp_arg(s->t, s);
            tcp_recv(s->t, t_recv);
            tcp_err(s->t, t_error);
            tcp_sent(s->t, t_sent);
        }
    } else {
        s->u = udp_new();
        if (s->u)
            udp_recv(s->u, u_recv, s);
    }
    if (!s->u && !s->t) {
        file_put(f);
        return -ENOBUFS;
    }
    return install(f, type & O_CLOEXEC);
}

void net_free(File *f) {
    Sock *s = f->priv;
    if (s->u)
        udp_remove(s->u);
    if (s->t) {
        tcp_arg(s->t, NULL);
        tcp_recv(s->t, NULL);
        tcp_err(s->t, NULL);
        tcp_sent(s->t, NULL);
        if (tcp_close(s->t) != ERR_OK)
            tcp_abort(s->t);
    }
    while (s->head)
        dequeue(s);
    release(s);
    f->priv = NULL;
}

int net_ready(File *f) {
    Sock *s = f->priv;
    int r = (s->head || s->eof) ? POLLIN : 0;
    if (s->err)
        r |= POLLERR | POLLIN | POLLOUT;
    if (s->eof)
        r |= POLLHUP | POLLRDHUP;
    if (s->u || (s->connected && s->t && tcp_sndbuf(s->t)))
        r |= POLLOUT;
    return r;
}

static void addr_out(void *p, u32 *len, struct sockaddr_in v) {
    if (!p || !len)
        return;
    memcpy(p, &v, MIN(*len, sizeof(v)));
    *len = sizeof(v);
}

long net_op(File *f, int op, u64 b, u64 c, u64 d, u64 e) {
    Sock *s = f->priv;
    struct sockaddr_in *a = (void *)b;
    ip_addr_t ip;
    u16 port;
    switch (op) {
        case SYS_bind:
        case SYS_connect: {
            if (c < sizeof(*a) || a->sin_family != AF_INET)
                return -EAFNOSUPPORT;
            ip.addr = a->sin_addr.s_addr;
            port = lwip_ntohs(a->sin_port);
            TRACE("ip %x:%u\n", ip.addr, port);
            err_t er;
            if (op == SYS_bind) {
                er = s->u ? udp_bind(s->u, &ip, port) : s->t ? tcp_bind(s->t, &ip, port) : ERR_CONN;
                return er ? -iperr(er) : 0;
            }
            if (s->err)
                return -s->err;
            if (s->connected)
                return 0;
            s->peer = *a;
            if (s->u) {
                er = udp_connect(s->u, &ip, port);
                s->connected = !er;
                return er ? -iperr(er) : 0;
            }
            if (!s->t)
                return -ENOTCONN;
            if (!s->connecting) {
                er = tcp_connect(s->t, &ip, port, t_conn);
                if (er)
                    return -iperr(er);
                s->connecting = 1;
                TRACE("tcp %x:%u\n", ip.addr, port);
            }
            return f->flags & O_NONBLOCK ? -EINPROGRESS : block(IO_WAIT, 0);
        }
        case SYS_getsockname: {
            u16 local = s->u ? s->u->local_port : s->t ? s->t->local_port : 0;
            addr_out((void *)b, (void *)c,
                     (struct sockaddr_in){.sin_family = AF_INET,
                                          .sin_port = lwip_htons(local),
                                          .sin_addr.s_addr = info.ip});
            return 0;
        }
        case SYS_getpeername:
            if (!s->connected)
                return -ENOTCONN;
            addr_out((void *)b, (void *)c, s->peer);
            return 0;
        case SYS_setsockopt:
            if (b == IPPROTO_TCP && c == TCP_NODELAY && s->t) {
                tcp_nagle_disable(s->t);
            }
            return 0;
        case SYS_getsockopt:
            if (*(u32 *)e < 4)
                return -EINVAL;
            *(u32 *)e = 4;
            *(int *)d = c == SO_ERROR                      ? s->err
                        : c == SO_TYPE                     ? s->type
                        : c == SO_RCVBUF || c == SO_SNDBUF ? 65536
                        : c == SO_DOMAIN                   ? AF_INET
                                                           : 0;
            return 0;
        case SYS_shutdown:
            if (s->t && s->connected)
                tcp_shutdown(s->t, b != SHUT_WR, b != SHUT_RD);
            return 0;
        default:
            return -EOPNOTSUPP;
    }
}

long net_io(File *f, void *p, size_t len, int wr, int flags, struct sockaddr *addr, u32 *alen) {
    Sock *s = f->priv;
    if (!len)
        return 0;
    if (wr) {
        if (s->err)
            return -s->err;
        if (s->u) {
            if (len > 65500)
                return -EMSGSIZE;
            struct pbuf *b = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
            if (!b)
                return -EAGAIN;
            pbuf_take(b, p, len);
            err_t er;
            if (addr) {
                struct sockaddr_in *a = (void *)addr;
                ip_addr_t ip = {a->sin_addr.s_addr};
                er = udp_sendto(s->u, b, &ip, lwip_ntohs(a->sin_port));
            } else
                er = udp_send(s->u, b);
            pbuf_free(b);
            return er ? -iperr(er) : (long)len;
        }
        if (!s->t || !s->connected)
            return -ENOTCONN;
        int n = MIN(len, (u64)tcp_sndbuf(s->t));
        if (!n)
            return -EAGAIN;
        err_t er = tcp_write(s->t, p, n, TCP_WRITE_FLAG_COPY);
        if (er)
            return -iperr(er);
        tcp_output(s->t);
        return n;
    }
    if (!s->head)
        return s->err ? -s->err : s->eof ? 0 : -EAGAIN;
    int done = 0;
    while (s->head && done < len) {
        struct packet *m = s->head;
        int n = MIN((size_t)(m->p->tot_len - m->used), len - done);
        pbuf_copy_partial(m->p, p + done, n, m->used);
        done += n;
        addr_out(addr, alen, s->u ? m->from : s->peer);
        if (flags & MSG_PEEK)
            break;
        m->used += n;
        if (s->t)
            tcp_recved(s->t, n);
        if (m->used == m->p->tot_len || s->u)
            dequeue(s);
        if (s->u)
            break;
    }
    return done;
}
