#pragma once
#include <stdint.h>

/* The UI texture belongs to this process. Clients can only submit SHM buffers. */
struct damage {
    int x, y, r, b;
};

struct texture {
    int w, h, stride, seq;
    struct damage pending;
    unsigned *pixels;
};

#define JM_VIEWS 16
extern struct texture textures[JM_VIEWS];
void compositor_track(int id, int pid);
int compositor_start(int, int);
void compositor_step(void);
void compositor_resize(int id, int w, int h);
void compositor_pointer(int, int, int, int);
void compositor_key(int, int);
void compositor_focus(int);
