/* JiMing: single-CPU amd64 machine layer. The kernel never uses FP registers. */
#include "k.h"
int trace_on, has_avx;
struct jm_info info = {.volume = 80};

void *memset(void *d, int c, size_t n) {
    void *r = d;
    u64 v = (u8)c * 0x0101010101010101ul;
    size_t m = n >> 3;
    __asm__ volatile("rep stosq" : "+c"(m), "+D"(d) : "a"(v) : "memory");
    m = n & 7;
    __asm__ volatile("rep stosb" : "+c"(m), "+D"(d) : "a"(v) : "memory");
    return r;
}

void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    size_t m = n >> 3;
    __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(m)::"memory");
    m = n & 7;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(m)::"memory");
    return r;
}

void *memmove(void *d, const void *s, size_t n) {
    if (d <= s || d >= s + n)
        return memcpy(d, s, n);
    while (n) {
        n--;
        ((u8 *)d)[n] = ((const u8 *)s)[n];
    }
    return d;
}

int memcmp(const void *a, const void *b, size_t n) {
    const u8 *s = a, *t = b;
    for (size_t i = 0; i < n; i++)
        if (s[i] != t[i])
            return s[i] - t[i];
    return 0;
}

void *memchr(const void *a, int c, size_t n) {
    const u8 *s = a;
    for (size_t i = 0; i < n; i++)
        if (s[i] == (u8)c)
            return (void *)(s + i);
    return NULL;
}

size_t strlen(const char *s) {
    const char *p = s;
    while (*p)
        p++;
    return p - s;
}

size_t strnlen(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i])
        i++;
    return i;
}

int strcmp(const char *s, const char *t) {
    while (*s && *s == *t) {
        s++;
        t++;
    }
    return (u8)*s - (u8)*t;
}

int strncmp(const char *s, const char *t, size_t n) {
    while (n && *s && *s == *t) {
        s++;
        t++;
        n--;
    }
    return n ? (u8)*s - (u8)*t : 0;
}

char *strchr(const char *s, int c) {
    do {
        if (*s == c)
            return (char *)s;
    } while (*s++);
    return NULL;
}

char *strrchr(const char *s, int c) {
    const char *p = NULL;
    do {
        if (*s == c)
            p = s;
    } while (*s++);
    return (char *)p;
}

void strcp(char *d, const char *s, size_t n) {
    if (n) {
        size_t l = strnlen(s, n - 1);
        memcpy(d, s, l);
        d[l] = 0;
    }
}

unsigned number(const char *s) {
    unsigned i = 0;
    while (*s >= '0' && *s <= '9')
        i = i * 10 + *s++ - '0';
    return i;
}

static int printbuf(char *s, size_t cap, const char *f, va_list ap) {
    size_t n = 0;
    if (!cap)
        return 0;
#define put(ch)                                                                                        \
    do {                                                                                               \
        char c_ = (ch);                                                                                \
        if (n + 1 < cap)                                                                               \
            s[n++] = c_;                                                                               \
    } while (0)
    while (*f) {
        if (*f != '%') {
            put(*f++);
            continue;
        }
        f++;
        char pad = *f == '0' ? '0' : ' ';
        int w = 0;
        while (*f >= '0' && *f <= '9')
            w = 10 * w + *f++ - '0';
        int big = 0;
        while (*f == 'l' || *f == 'z') {
            f++;
            big = 1;
        }
        char k = *f++;
        if (k == 's') {
            const char *t = va_arg(ap, const char *);
            if (!t)
                t = "(null)";
            while (*t && n + 1 < cap)
                put(*t++);
            continue;
        }
        if (k == 'c') {
            int a = va_arg(ap, int);
            put(a);
            continue;
        }
        if (k == '%') {
            put('%');
            continue;
        }
        if (k == 'p')
            big = 1;
        u64 a = big ? va_arg(ap, u64) : va_arg(ap, u32);
        if (k == 'i' || k == 'd') {
            if (!big)
                a = (i64)(int)a;
            if ((i64)a < 0) {
                put('-');
                a = -a;
            }
        }
        int b = k == 'x' || k == 'p' ? 16 : 10;
        char tmp[24];
        int j = 0;
        do {
            tmp[j++] = "0123456789abcdef"[a % b];
            a /= b;
        } while (a);
        while (w-- > j)
            put(pad);
        while (j)
            put(tmp[--j]);
    }
    s[n] = 0;
    return n;
#undef put
}

int fmt(char *s, size_t n, const char *f, ...) {
    va_list va;
    va_start(va, f);
    int m = printbuf(s, n, f, va);
    va_end(va);
    return m;
}

static void serial_init(void) {
    outb(0x3f9, 0);
    outb(0x3fb, 128);
    outb(0x3f8, 1);
    outb(0x3f9, 0);
    outb(0x3fb, 3);
    outb(0x3fa, 7);
    outb(0x3fc, 3);
}

void serial(const void *s, u64 n) {
    if (inb(0x3fd) == 255)
        return;
    const u8 *t = s;
    while (n--) {
        for (int i = 0; !(inb(0x3fd) & 32) && i < 10000; i++)
            relax();
        outb(0x3f8, *t++);
    }
}

void logk(const char *f, ...) {
    char s[1536];
    va_list a;
    va_start(a, f);
    int n = printbuf(s, sizeof(s), f, a);
    va_end(a);
    serial(s, n);
}

void panic(const char *f, ...) {
    char s[1024];
    va_list a;
    va_start(a, f);
    printbuf(s, sizeof(s), f, a);
    va_end(a);
    logk("\n[JiMing HALT] %s\n", s);
    for (;;)
        __asm__ volatile("cli;hlt");
}

static u64 origin, khz, epoch, rand0;

static int cmos(int x) {
    outb(0x70, x);
    return inb(0x71);
}

static int rtc(int x) {
    int v = cmos(x);
    return (cmos(11) & 4) ? v : (v & 15) + (v >> 4) * 10;
}

static void clock_init(void) {
    while (cmos(10) & 128)
        relax();
    int y = 2000 + rtc(9), m = rtc(8), d = rtc(7);
    if (m < 3)
        m += 12, y--;
    u64 days = 365L * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 719469;
    epoch = (days * 86400 + rtc(4) * 3600 + rtc(2) * 60 + rtc(0)) * NS;
    /* One-shot channel 2 to derive a stable TSC -> ns multiplier. */
    u8 g = inb(0x61);
    outb(0x61, g & ~3);
    outb(0x43, 0xb0);
    outb(0x42, 23864 & 255);
    outb(0x42, 23864 >> 8);
    origin = rdtsc();
    outb(0x61, (g & ~2) | 1);
    while (!(inb(0x61) & 32))
        relax();
    khz = (rdtsc() - origin) / 20;
    outb(0x61, g);
    if (!khz)
        khz = 1000000;
    rand0 = origin ^ epoch ^ rdtsc();
    logk("tsc %lu kHz  rtc %lu\n", khz, epoch / NS);
    outb(0x20, 0x11);
    outb(0xa0, 0x11);
    outb(0x21, 32);
    outb(0xa1, 40);
    outb(0x21, 4);
    outb(0xa1, 2);
    outb(0x21, 1);
    outb(0xa1, 1);
    outb(0x21, 0xfe);
    outb(0xa1, 255);
    outb(0x43, 0x34);
    outb(0x40, 4773 & 255);
    outb(0x40, 4773 >> 8);
}

u64 now(void) {
    u64 t = rdtsc() - origin;
    return t / khz * MS + t % khz * MS / khz;
}

u64 wall(void) {
    return epoch + now();
}

u64 clk(int id) {
    if (id == 0 || id == 5 || id == 11)
        return wall();
    if (id == 2)
        return proc->cpu;
    if (id == 3)
        return cur->cpu;
    return now();
}

u64 ns(const struct timespec *t) {
    return t->tv_sec * NS + t->tv_nsec;
}

void tots(u64 n, struct timespec *t) {
    t->tv_sec = n / NS;
    t->tv_nsec = n % NS;
}

u64 random64(void) {
    u64 x = rand0 + rdtsc();
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rand0 = x;
    return x * 0x2545f4914f6cdd1dUL;
}

static u64 gdt[7] = {0, 0x00af9a000000fffful, 0x00cf92000000fffful, 0x00cff2000000fffful,
                     0x00affa000000fffful};

static struct PACK {
    u32 a;
    u64 rsp0, b[11];
    u16 c, iopb;
} tss;

static struct PACK {
    u16 a, cs, gate, b;
    u32 c, z;
} idt[256];

struct PACK table {
    u16 len;
    u64 base;
};

extern char kstacktop[], sysentry[], *vectors[];

static void cpu_init(void) {
    {
        u32 a, b, c, d;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        if ((c & (1u << 26)) && (c & (1u << 28))) {
            u64 x;
            __asm__ volatile("mov %%cr4,%0" : "=r"(x));
            x |= 1ul << 18;
            __asm__ volatile("mov %0,%%cr4" ::"r"(x) : "memory");
            __asm__ volatile("xsetbv" ::"c"(0), "a"(7), "d"(0));
            has_avx = 1;
        }
    }
    tss.rsp0 = (u64)kstacktop;
    tss.iopb = sizeof(tss);
    u64 t = (u64)&tss;
    gdt[5] = 0x890000000000ul | (sizeof(tss) - 1) | ((t & 0xffffff) << 16) | ((t & 0xff000000) << 32);
    gdt[6] = t >> 32;
    for (int i = 0; i < 48; i++) {
        u64 addr = (u64)vectors[i];
        idt[i] = (typeof(*idt)){addr, 8, 0x8e00, addr >> 16, addr >> 32, 0};
    }
    struct table a = {sizeof(gdt) - 1, (u64)gdt}, b = {sizeof(idt) - 1, (u64)idt};
    __asm__ volatile("lgdt %0; lidt %1; ltr %w2" ::"m"(a), "m"(b), "r"(40) : "memory");
    wmsr(0xc0000081, 0x0013000800000000UL);
    wmsr(0xc0000082, (u64)sysentry);
    wmsr(0xc0000084, 0x47700);
    /* Write combining for the video aperture, PWT+PCD index 3 is kept UC. */
    wmsr(0x277, 0x0007040600070106ul);
}

void kmain(void) {
    serial_init();
    logk("\nJiMing | first light : amd64\n");
    cpu_init();
    clock_init();
    memory_init();
    drivers_init();
    fs_init();
    net_init();
    thread_start();
}

long strtol(const char *s, char **end, int base) {
    long v = 0;
    while (*s == ' ' || *s == '\t')
        s++;
    int neg = *s == '-';
    if (neg)
        s++;
    if (!base)
        base = 10;
    while (*s >= '0' && *s <= '9' && *s - '0' < base)
        v = v * base + *s++ - '0';
    if (end)
        *end = (char *)s;
    return neg ? -v : v;
}
