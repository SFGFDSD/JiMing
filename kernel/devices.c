/* PCI configuration mechanism 1, PIIX IDE, VBE, i8042 and Intel AC'97. */
#include "k.h"

u32 pci_rd(u32 dev, int r) {
    outl(0xcf8, dev | (r & 252));
    return inl(0xcfc);
}

void pci_wr(u32 dev, int r, u32 val) {
    outl(0xcf8, dev | (r & 252));
    outl(0xcfc, val);
}

u32 pci_find(u16 v, u16 id) {
    for (unsigned dev = 0x80000000; dev < 0x80010000; dev += 0x100)
        if (pci_rd(dev, 0) == (v | ((u32)id << 16)))
            return dev;
    return 0;
}

static u16 bm;

struct PACK prd {
    u32 addr;
    u16 len, flags;
};
static struct prd prdt[2] ALIGNED(16);

static bool ata_wait(int drq) {
    for (int t = 0; t < 5000000; t++) {
        u8 status = inb(0x1f7);
        if (status & 128)
            continue;
        if (status & 1)
            return false;
        if (!drq || (status & 8))
            return true;
    }
    return false;
}

static void ata_select(u32 lba, u32 blocks) {
    outb(0x1f6, 0xe0 | (lba >> 24));
    for (int t = 0; t < 4; t++)
        inb(0x3f6);
    outb(0x1f2, blocks);
    outb(0x1f3, lba);
    outb(0x1f4, lba >> 8);
    outb(0x1f5, lba >> 16);
}

int disk_io(u32 lba, void *buf, u32 blocks, int wr) {
    if (!blocks || blocks > 128 || lba < (wr ? 1048576u : 2048u) || lba > 2097152u - blocks)
        return -EINVAL;
    if (!ata_wait(0)) {
        logk("IDE busy before %u st=%x\n", lba, inb(0x1f7));
        return -EIO;
    }
    if (bm && !(P(buf) & 1)) {
        u32 pa = P(buf), len = blocks * 512, m = MIN(65536u - (pa & 65535), len);
        prdt[0] = (struct prd){pa, m, m == len ? 0x8000 : 0};
        prdt[1] = (struct prd){pa + m, len - m, 0x8000};
        outb(bm, wr ? 0 : 8);
        outb(bm + 2, 6);
        outl(bm + 4, P(prdt));
        ata_select(lba, blocks);
        __asm__ volatile("mfence" ::: "memory");
        outb(0x1f7, wr ? 0xca : 0xc8);
        outb(bm, wr ? 1 : 9);
        int tries = 10000000;
        u8 s = 0;
        while (--tries) {
            s = inb(bm + 2);
            if ((s & 2) || !(s & 1))
                break;
            if (!(tries & 127))
                relax();
        }
        outb(bm, 0);
        outb(bm + 2, 6);
        __asm__ volatile("mfence" ::: "memory");
        if (tries && !(s & 2) && ata_wait(0))
            return 0;
        logk("IDE: falling back to PIO s=%x lba=%u st=%x\n", s, lba, inb(0x1f7));
        bm = 0;
        outb(0x3f6, 6);
        u64 end = now() + 10000;
        while (now() < end)
            relax();
        outb(0x3f6, 2);
        end = now() + 3 * MS;
        while (now() < end)
            relax();
        outb(0x1f6, 0xe0);
        ata_wait(0);
    }
    ata_select(lba, blocks);
    outb(0x1f7, wr ? 0x30 : 0x20);
    for (u32 b = 0; b < blocks; b++) {
        if (!ata_wait(1))
            return -EIO;
        int n = 256;
        if (wr)
            __asm__ volatile("rep outsw" : "+S"(buf), "+c"(n) : "d"(0x1f0) : "memory");
        else
            __asm__ volatile("rep insw" : "+D"(buf), "+c"(n) : "d"(0x1f0) : "memory");
    }
    return ata_wait(0) ? 0 : -EIO;
}

int disk_sync(void) {
    if (!ata_wait(0))
        return -EIO;
    outb(0x1f7, 0xe7);
    return ata_wait(0) ? 0 : -EIO;
}

static void ide(void) {
    u32 dev = pci_find(0x8086, 0x7010);
    if (!dev)
        dev = pci_find(0x8086, 0x7111);
    if (!dev)
        dev = pci_find(0x8086, 0x269e);
    if (dev) {
        pci_wr(dev, 4, (pci_rd(dev, 4) & 65535) | 5);
        u32 bar = pci_rd(dev, 0x20);
        if ((bar & 1) && bar != 0xffffffff)
            bm = bar & ~3;
    }
    outb(0x3f6, 2);
    logk("IDE primary BM=%x\n", bm);
}

u64 phys_screen(void) {
    return *(u32 *)V(0x6228);
}

static void video(void) {
    info.width = *(u16 *)V(0x6212);
    info.height = *(u16 *)V(0x6214);
    info.pitch = *(u16 *)V(0x6210);
    logk("VBE %ux%u (%u) at %lx\n", info.width, info.height, info.pitch, phys_screen());
    /* Draw a small rising-sun mark while the window server starts. */
    u32 *v = V(phys_screen());
    for (int y = 0; y < (int)info.height; y++)
        for (int x = 0; x < (int)info.width; x++) {
            int dx = x - info.width / 2, dy = y - info.height / 2, r = dx * dx + dy * dy;
            v[y * (info.pitch / 4) + x] = r < 26 * 26 && dy < 3                  ? 0xffcd84
                                          : (dy > 7 && dy < 12 && dx * dx < 900) ? 0x65e6d7
                                                                                 : 0x0b1c32;
        }
}
static struct jm_event input[256];
static u32 er, ew;

static void put(int type, int code, int a, int b) {
    if (ew - er >= 256)
        er++;
    input[ew++ % 256] = (struct jm_event){type, code, a, b};
    notify();
}

long device_read(void *p, u64 size) {
    int n = 0;
    while (ew != er && size >= sizeof(*input)) {
        memcpy(p + n, &input[er++ % 256], sizeof(*input));
        n += sizeof(*input);
        size -= sizeof(*input);
    }
    return n ? n : -EAGAIN;
}

static void pswait(void) {
    for (int i = 0; i < 100000; i++)
        if (!(inb(0x64) & 2))
            break;
}

static void ctl(u8 x) {
    pswait();
    outb(0x64, x);
}

static void psdata(u8 x) {
    pswait();
    outb(0x60, x);
}

static u8 psget(void) {
    for (int i = 0; i < 50000; i++)
        if (inb(0x64) & 1)
            return inb(0x60);
    return 255;
}

static u8 mouse(u8 x) {
    ctl(0xd4);
    psdata(x);
    return psget();
}

static int msize = 3;

static void psinit(void) {
    ctl(0xad);
    ctl(0xa7);
    for (int i = 0; i < 128 && (inb(0x64) & 1); i++)
        inb(0x60);
    ctl(0x20);
    u8 conf = psget();
    ctl(0x60);
    psdata((conf | 64) & ~0x33);
    ctl(0xae);
    ctl(0xa8);
    mouse(0xf6);
    mouse(0xf3);
    mouse(200);
    mouse(0xf3);
    mouse(100);
    mouse(0xf3);
    mouse(80);
    mouse(0xf2);
    if (psget() == 3)
        msize = 4;
    mouse(0xf4);
    psdata(0xf4);
    psget();
    logk("i8042 pointer packet %d\n", msize);
}

static void ps_poll(void) {
    static u8 pkt[4];
    static int n, e0;
    for (int i = 0; i < 256; i++) {
        u8 s = inb(0x64);
        if (!(s & 1))
            break;
        u8 c = inb(0x60);
        if (s & 32) {
            if (!n && !(c & 8))
                continue;
            pkt[n++] = c;
            if (n == msize) {
                n = 0;
                int dx = (int)pkt[1] - (pkt[0] & 16 ? 256 : 0),
                    dy = (int)pkt[2] - (pkt[0] & 32 ? 256 : 0);
                put(JM_MOUSE, pkt[0] & 7, dx, -dy);
                if (msize == 4 && pkt[3])
                    put(JM_WHEEL, 0, ((int8_t)(pkt[3] << 4)) >> 4, 0);
            }
        } else {
            if (c == 224) {
                e0 = 128;
                continue;
            }
            put(JM_KEY, (c & 127) | e0, !(c & 128), 0);
            e0 = 0;
        }
    }
}

/* AC97 PCM-out. A descriptor is published only after its final sample. */
struct PACK bdl {
    u32 addr;
    u16 count, ctrl;
};
static struct bdl audio[32] ALIGNED(128);
static int mixer, bus, tail, head, fill;

static void volume(u32 vol) {
    info.volume = MIN(vol, 100u);
    if (!bus)
        return;
    int m = 31 - (info.volume * 31 / 100);
    outw(mixer + 2, vol ? m * 257 : 0x8000);
}

static void sound_reset(void) {
    if (!bus)
        return;
    outb(bus + 0x1b, 0);
    outb(bus + 0x1b, 2);
    for (int i = 0; i < 2000 && (inb(bus + 0x1b) & 2); i++)
        relax();
    outl(bus + 0x10, P(audio));
    outw(bus + 0x16, 0x1c);
    head = tail = fill = 0;
}

static void sound_init(void) {
    u32 dev = pci_find(0x8086, 0x2415);
    if (!dev)
        return;
    pci_wr(dev, 4, (pci_rd(dev, 4) & 65535) | 5);
    mixer = pci_rd(dev, 16) & 0xfffc;
    bus = pci_rd(dev, 20) & 0xfffc;
    if (!bus || !mixer)
        return;
    outl(bus + 0x2c, 2);
    outw(mixer, 0);
    outw(mixer + 0x26, 0);
    outw(mixer + 0x2a, 1);
    outw(mixer + 0x2c, 48000);
    outw(mixer + 0x18, 0x0808);
    volume(info.volume);
    for (int i = 0; i < 32; i++)
        audio[i] = (struct bdl){page(), 2048, 0};
    sound_reset();
    info.audio = 1;
    logk("AC97 codec=%x bus=%x rate=%u\n", mixer, bus, inw(mixer + 0x2c));
}

static void sound_poll(void) {
    if (!bus || tail == head)
        return;
    int old = head;
    u16 sr = inw(bus + 0x16);
    int civ = inb(bus + 0x14) & 31;
    if ((sr & 1) && (sr & 4)) {
        head = tail;
        info.underruns++;
        outw(bus + 0x16, 0x1c);
    } else
        while (head != tail && (head & 31) != civ)
            head++;
    if (head != old) {
        info.samples += (head - old) * 1024;
        notify();
    }
}

long sound_write(const void *p, u64 n) {
    if (!bus)
        return -ENODEV;
    sound_poll();
    u64 k = 0;
    while (k < n && tail - head < 9) {
        int i = tail & 31;
        u64 m = MIN(n - k, PAGE - fill);
        memcpy(V(audio[i].addr) + fill, p + k, m);
        k += m;
        fill += m;
        if (fill == 4096) {
            fill = 0;
            tail++;
            __asm__ volatile("mfence" ::: "memory");
            outb(bus + 0x15, i);
            outb(bus + 0x1b, 1);
        }
    }
    return k ? k : n ? -EAGAIN : 0;
}

int dev_ready(int kind) {
    if (kind == INPUT)
        return er != ew ? POLLIN : 0;
    if (kind == SOUND)
        return tail - head < 9 ? POLLOUT : 0;
    return POLLIN | POLLOUT;
}

long device_ctl(int req, u64 a) {
    switch (req) {
        case JM_INFO:
            info.uptime_ms = now() / MS;
            memcpy((void *)a, &info, sizeof(info));
            return 0;
        case JM_VOLUME:
            volume(a);
            return 0;
        case JM_AUDIO_DELAY:
            return (tail - head) * 1024 + fill / 4;
        case JM_AUDIO_FLUSH:
            sound_reset();
            return 0;
        case JM_POWER:
            if (fs_flush() || disk_sync())
                return -EIO;
            outw(0x604, 0x2000);
            outw(0x4004, 0x3400);
            outw(0xb004, 0x2000);
            return 0;
        case JM_RESTART:
            if (fs_flush() || disk_sync())
                return -EIO;
            ctl(0xfe);
            return 0;
        default:
            return -ENOTTY;
    }
}

void drivers_init(void) {
    ide();
    video();
    psinit();
    sound_init();
}

void dev_poll(void) {
    ps_poll();
    sound_poll();
    net_poll();
}
