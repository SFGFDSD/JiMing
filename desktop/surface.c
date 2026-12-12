/* Dawn, JiMing's SHM-only Wayland compositor. libwayland provides the wire
 * codec and shm validation, the shell, seat and surface policies are ours. */
#define _GNU_SOURCE
#include "surface.h"
#include <wayland-server.h>
#include "xdg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdbool.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/mman.h>

typedef struct wl_client Client;
typedef struct wl_resource Res;
#define REQ Client *c, Res *r
#define BIND Client *c, void *data, uint32_t v, uint32_t id
#define CLEANUP(name) static void name(Res *r)
#define ARG(t) t *obj = wl_resource_get_user_data(r)
#define NEW(type, v) wl_resource_create(c, &type##_interface, v, id)
#define IMPL(res, ops, data, fn) wl_resource_set_implementation(res, &ops, data, fn)
static struct wl_display *display;
static struct wl_event_loop *loop;
static int winw, winh, keyfd, keylen, selected;
static uint32_t mods;
struct texture textures[JM_VIEWS];

typedef struct {
    Res *res, *buf, *xdg, *top, *popup;
    struct wl_list callbacks;
    struct wl_listener lost;
    int configured, attached, id;
    struct damage damage;
} Surface;

struct seat {
    Client *c;
    Res *ptr, *key, *screen;
    int inside, focus, buttons;
};
static struct seat seats[24];

/* A client can only draw into its assigned shell slot. SO_PEERCRED comes
 * from the kernel, rather than the untrusted title or the Wayland app_id. */
static struct {
    int pid, w, h;
    Surface *top;
} targets[JM_VIEWS];

static int owner(Client *c) {
    pid_t pid;
    wl_client_get_credentials(c, &pid, NULL, NULL);
    if (pid > 0)
        for (int i = 1; i < JM_VIEWS; i++)
            if (targets[i].pid == pid)
                return i;
    return 0;
}

void compositor_track(int id, int pid) {
    if (!id || id >= JM_VIEWS)
        return;
    targets[id].pid = pid;
    targets[id].top = NULL;
    free(textures[id].pixels);
    textures[id] = (struct texture){0};
}

static struct seat *seat(Client *c) {
    for (int i = 0; i < 24; i++)
        if (seats[i].c == c)
            return seats + i;
    for (int i = 0; i < 24; i++)
        if (!seats[i].c) {
            seats[i].c = c;
            return seats + i;
        }
    return seats;
}

static void reset(struct seat *s) {
    if (!s->ptr && !s->key && !s->screen)
        memset(s, 0, sizeof(*s));
}

static uint32_t serial(void) {
    return wl_display_next_serial(display);
}

static uint32_t ticks(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void del(REQ) {
    wl_resource_destroy(r);
}

static void ignore(REQ) {
}

static void ignore_r(REQ, Res *b) {
}

static void ignore_i(REQ, int32_t x) {
}

static void ignore_ii(REQ, int32_t x, int32_t y) {
}

static void ignore_u(REQ, uint32_t x) {
}

static void ignore_s(REQ, const char *x) {
}

static void rect(REQ, int32_t x, int32_t y, int32_t w, int32_t h) {
}

/* Buffer scale is one; only update the union of submitted damage.
 * Saturate before converting from signed protocol coordinates. */
static void damage_add(struct damage *d, struct damage p) {
    if (p.r <= p.x || p.b <= p.y)
        return;
    if (!d->r) {
        *d = p;
        return;
    }
    if (p.x < d->x)
        d->x = p.x;
    if (p.y < d->y)
        d->y = p.y;
    if (p.r > d->r)
        d->r = p.r;
    if (p.b > d->b)
        d->b = p.b;
}

static int clip(int64_t n, int bound) {
    return n < 0 ? 0 : n > bound ? bound : (int)n;
}

static void damage(REQ, int32_t x, int32_t y, int32_t w, int32_t h) {
    ARG(Surface);
    damage_add(&obj->damage, (struct damage){clip(x, 4096), clip(y, 4096), clip((int64_t)x + w, 4096),
                                             clip((int64_t)y + h, 4096)});
}

static void pointframe(Res *p) {
    if (wl_resource_get_version(p) >= 5)
        wl_pointer_send_frame(p);
}

void compositor_focus(int id) {
    Surface *view = targets[selected].top;
    if (selected != id) {
        if (view) {
            struct seat *s = seat(wl_resource_get_client(view->res));
            if (s->focus && s->key)
                wl_keyboard_send_leave(s->key, serial(), view->res);
            if (s->inside && s->ptr) {
                wl_pointer_send_leave(s->ptr, serial(), view->res);
                pointframe(s->ptr);
            }
            s->inside = s->focus = s->buttons = 0;
        }
        mods = 0;
        selected = id;
        view = targets[id].top;
    }
    if (!view)
        return;
    struct seat *s = seat(wl_resource_get_client(view->res));
    if (s->key && !s->focus) {
        struct wl_array a;
        wl_array_init(&a);
        wl_keyboard_send_enter(s->key, serial(), view->res, &a);
        wl_keyboard_send_modifiers(s->key, serial(), mods, 0, 0, 0);
        s->focus = 1;
    }
}

void compositor_key(int key, int down) {
    Surface *view = targets[selected].top;
    if (!view)
        return;
    struct seat *s = seat(wl_resource_get_client(view->res));
    if (!s->key)
        return;
    int m = key == 42 || key == 54 ? 1 : key == 29 || key == 97 ? 4 : key == 56 || key == 100 ? 8 : 0;
    if (down)
        mods |= m;
    else
        mods &= ~m;
    compositor_focus(selected);
    wl_keyboard_send_key(s->key, serial(), ticks(), key, down);
    if (m)
        wl_keyboard_send_modifiers(s->key, serial(), mods, 0, 0, 0);
}

void compositor_pointer(int x, int y, int buttons, int wheel) {
    Surface *view = targets[selected].top;
    if (!view)
        return;
    struct seat *s = seat(wl_resource_get_client(view->res));
    Res *p = s->ptr;
    if (!p)
        return;
    uint32_t now = ticks();
    if (x < 0 || y < 0 || x >= targets[selected].w || y >= targets[selected].h) {
        if (s->inside) {
            wl_pointer_send_leave(p, serial(), view->res);
            s->inside = 0;
            pointframe(p);
        }
        s->buttons = 0;
        return;
    }
    if (!s->inside) {
        wl_pointer_send_enter(p, serial(), view->res, x * 256, y * 256);
        s->inside = 1;
    }
    wl_pointer_send_motion(p, now, x * 256, y * 256);
    for (int i = 0; i < 3; i++)
        if ((s->buttons ^ buttons) & (1 << i))
            wl_pointer_send_button(p, serial(), now, 272 + i, (buttons >> i) & 1);
    s->buttons = buttons;
    if (wheel) {
        if (wl_resource_get_version(p) >= 5) {
            wl_pointer_send_axis_source(p, WL_POINTER_AXIS_SOURCE_WHEEL);
            wl_pointer_send_axis_discrete(p, 0, wheel);
        }
        wl_pointer_send_axis(p, now, 0, wheel * 12 * 256);
    }
    pointframe(p);
}

static void lost(struct wl_listener *l, void *d) {
    Surface *s = wl_container_of(l, s, lost);
    s->buf = NULL;
    wl_list_remove(&l->link);
}

static void attach(REQ, Res *buf, int32_t x, int32_t y) {
    ARG(Surface);
    if (obj->buf)
        wl_list_remove(&obj->lost.link);
    obj->buf = buf;
    obj->attached = 1;
    if (buf) {
        obj->lost.notify = lost;
        wl_resource_add_destroy_listener(buf, &obj->lost);
    }
}

static void frame(REQ, uint32_t id) {
    ARG(Surface);
    Res *cb = NEW(wl_callback, 1);
    wl_list_insert(obj->callbacks.prev, wl_resource_get_link(cb));
}

static void done(Surface *s) {
    Res *cb, *n;
    wl_resource_for_each_safe(cb, n, &s->callbacks) {
        wl_callback_send_done(cb, ticks());
        wl_list_remove(wl_resource_get_link(cb));
        wl_resource_destroy(cb);
    }
}

static void configure(Surface *s) {
    if (!s->xdg || !s->top)
        return;
    struct wl_array a;
    wl_array_init(&a);
    *(uint32_t *)wl_array_add(&a, 4) = XDG_TOPLEVEL_STATE_ACTIVATED;
    xdg_toplevel_send_configure(s->top, targets[s->id].w, targets[s->id].h, &a);
    xdg_surface_send_configure(s->xdg, serial());
    wl_array_release(&a);
    s->configured = 1;
}

void compositor_resize(int id, int w, int h) {
    if (w != targets[id].w || h != targets[id].h) {
        targets[id].w = w;
        targets[id].h = h;
        if (targets[id].top)
            configure(targets[id].top);
    }
}

static void commit(REQ) {
    ARG(Surface);
    if (!obj->configured && obj->top) {
        configure(obj);
        struct seat *s = seat(c);
        if (s->screen)
            wl_surface_send_enter(r, s->screen);
    }
    Res *buf = obj->buf;
    if (buf) {
        struct wl_shm_buffer *b = wl_shm_buffer_get(buf);
        if (b && obj->top && obj->id && owner(c) == obj->id) {
            struct texture *canvas = &textures[obj->id];
            int w = wl_shm_buffer_get_width(b), h = wl_shm_buffer_get_height(b),
                stride = wl_shm_buffer_get_stride(b);
            if (w > 0 && h > 0 && w <= 4096 && h <= 4096 && stride >= 4 * w) {
                wl_shm_buffer_begin_access(b);
                char *src = wl_shm_buffer_get_data(b);
                bool resized = w != canvas->w || h != canvas->h;
                if (resized) {
                    void *next = realloc(canvas->pixels, 4ul * w * h);
                    if (!next) {
                        wl_shm_buffer_end_access(b);
                        wl_client_post_no_memory(c);
                        return;
                    }
                    canvas->pixels = next;
                    canvas->w = w;
                    canvas->h = h;
                    canvas->stride = w * 4;
                    canvas->pending = (struct damage){0};
                    fprintf(stderr, "[Dawn] SHM %d x %d\n", w, h);
                }
                struct damage d = obj->damage;
                if (resized || targets[obj->id].top != obj || !canvas->seq || !d.r || d.x >= w ||
                    d.y >= h)
                    d = (struct damage){0, 0, w, h};
                d.r = clip(d.r, w);
                d.b = clip(d.b, h);
                if (!d.x && d.r == w && w * 4 == stride)
                    memcpy(canvas->pixels + w * d.y, src + stride * d.y, (size_t)stride * (d.b - d.y));
                else
                    for (int i = d.y; i < d.b; i++)
                        memcpy(canvas->pixels + i * w + d.x, src + (size_t)i * stride + 4 * d.x,
                               4 * (d.r - d.x));
                damage_add(&canvas->pending, d);
                canvas->seq++;
                targets[obj->id].top = obj;
                if (selected == obj->id)
                    compositor_focus(selected);
                wl_shm_buffer_end_access(b);
            }
        }
        wl_buffer_send_release(buf);
        wl_list_remove(&obj->lost.link);
        obj->buf = NULL;
    }
    obj->attached = 0;
    obj->damage = (struct damage){0};
    done(obj);
}

CLEANUP(gone) {
    ARG(Surface);
    if (targets[obj->id].top == obj)
        targets[obj->id].top = NULL;
    if (obj->buf)
        wl_list_remove(&obj->lost.link);
    done(obj);
    free(obj);
}
static const struct wl_surface_interface surf_ops = {.destroy = del,
                                                     .attach = attach,
                                                     .damage = damage,
                                                     .frame = frame,
                                                     .set_opaque_region = ignore_r,
                                                     .set_input_region = ignore_r,
                                                     .commit = commit,
                                                     .set_buffer_transform = ignore_i,
                                                     .set_buffer_scale = ignore_i,
                                                     .damage_buffer = damage,
                                                     .offset = ignore_ii};

static void surface(REQ, uint32_t id) {
    Surface *s = calloc(1, sizeof(*s));
    s->id = owner(c);
    wl_list_init(&s->callbacks);
    s->res = NEW(wl_surface, wl_resource_get_version(r));
    IMPL(s->res, surf_ops, s, gone);
}

static void region(REQ, uint32_t id) {
    static const struct wl_region_interface ops = {del, rect, rect};
    IMPL(NEW(wl_region, 1), ops, NULL, NULL);
}

static void bind_compositor(BIND) {
    static const struct wl_compositor_interface ops = {surface, region};
    IMPL(NEW(wl_compositor, v), ops, NULL, NULL);
}

static void fullscreen(REQ, Res *o) {
    ARG(Surface);
    configure(obj);
}

static void unsetfull(REQ) {
    fullscreen(c, r, NULL);
}

static void get_top(REQ, uint32_t id) {
    ARG(Surface);
    static const struct xdg_toplevel_interface ops = {.destroy = del,
                                                      .set_parent = ignore_r,
                                                      .set_title = ignore_s,
                                                      .set_app_id = ignore_s,
                                                      .set_max_size = ignore_ii,
                                                      .set_min_size = ignore_ii,
                                                      .set_maximized = unsetfull,
                                                      .unset_maximized = unsetfull,
                                                      .set_fullscreen = fullscreen,
                                                      .unset_fullscreen = unsetfull,
                                                      .set_minimized = ignore};
    if (!obj->id) {
        wl_resource_post_error(r, XDG_WM_BASE_ERROR_INVALID_SURFACE_STATE, "unregistered window");
        return;
    }
    fprintf(stderr, "[Dawn] xdg shell window %d, process %d\n", obj->id, targets[obj->id].pid);
    obj->top = NEW(xdg_toplevel, 1);
    IMPL(obj->top, ops, obj, NULL);
}

static void grab(REQ, Res *s, uint32_t serial) {
}

static void get_popup(REQ, uint32_t id, Res *parent, Res *pos) {
    ARG(Surface);
    static const struct xdg_popup_interface ops = {.destroy = del, .grab = grab};
    obj->popup = NEW(xdg_popup, 1);
    IMPL(obj->popup, ops, obj, NULL);
    xdg_popup_send_popup_done(obj->popup);
}

static void xsurface(REQ, uint32_t id, Res *surface) {
    Surface *s = wl_resource_get_user_data(surface);
    static const struct xdg_surface_interface ops = {del, get_top, get_popup, rect, ignore_u};
    s->xdg = NEW(xdg_surface, 1);
    IMPL(s->xdg, ops, s, NULL);
}

static void xpos(REQ, uint32_t id) {
    static const struct xdg_positioner_interface ops = {.destroy = del,
                                                        .set_size = ignore_ii,
                                                        .set_anchor_rect = rect,
                                                        .set_anchor = ignore_u,
                                                        .set_gravity = ignore_u,
                                                        .set_constraint_adjustment = ignore_u,
                                                        .set_offset = ignore_ii};
    IMPL(NEW(xdg_positioner, 1), ops, NULL, NULL);
}

static void bind_shell(BIND) {
    static const struct xdg_wm_base_interface ops = {del, xpos, xsurface, ignore_u};
    IMPL(NEW(xdg_wm_base, v), ops, NULL, NULL);
}

CLEANUP(ptr_gone) {
    ARG(struct seat);
    obj->ptr = NULL;
    obj->inside = 0;
    reset(obj);
}

CLEANUP(kbd_gone) {
    ARG(struct seat);
    obj->key = NULL;
    obj->focus = 0;
    reset(obj);
}

CLEANUP(screen_gone) {
    ARG(struct seat);
    obj->screen = NULL;
    reset(obj);
}

static void cursor(REQ, uint32_t serial, Res *s, int32_t x, int32_t y) {
}

static void pointer(REQ, uint32_t id) {
    struct seat *s = seat(c);
    static const struct wl_pointer_interface ops = {cursor, del};
    s->ptr = NEW(wl_pointer, wl_resource_get_version(r));
    IMPL(s->ptr, ops, s, ptr_gone);
}

static void keyboard(REQ, uint32_t id) {
    struct seat *s = seat(c);
    static const struct wl_keyboard_interface ops = {del};
    s->key = NEW(wl_keyboard, wl_resource_get_version(r));
    IMPL(s->key, ops, s, kbd_gone);
    if (wl_resource_get_version(r) >= 4)
        wl_keyboard_send_repeat_info(s->key, 26, 420);
    wl_keyboard_send_keymap(s->key, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, keyfd, keylen);
}

static void bind_seat(BIND) {
    static const struct wl_seat_interface ops = {
        .get_pointer = pointer, .get_keyboard = keyboard, .release = del};
    Res *r = NEW(wl_seat, v);
    IMPL(r, ops, NULL, NULL);
    wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    if (v >= 2)
        wl_seat_send_name(r, "Dawn seat");
}

static void bind_output(BIND) {
    static const struct wl_output_interface ops = {del};
    Res *r = NEW(wl_output, v);
    struct seat *s = seat(c);
    s->screen = r;
    IMPL(r, ops, s, screen_gone);
    wl_output_send_geometry(r, 0, 0, 338, 211, WL_OUTPUT_SUBPIXEL_UNKNOWN, "JiMing", "Daybreak", 0);
    wl_output_send_mode(r, 3, winw, winh, 60000);
    if (v >= 2) {
        wl_output_send_scale(r, 1);
        wl_output_send_done(r);
    }
}

static void dsrc(REQ, uint32_t id) {
    static const struct wl_data_source_interface ops = {ignore_s, del, ignore_u};
    IMPL(NEW(wl_data_source, wl_resource_get_version(r)), ops, NULL, NULL);
}

static void dselect(REQ, Res *src, uint32_t serial) {
}

static void drag(REQ, Res *a, Res *b, Res *d, uint32_t serial) {
}

static void ddev(REQ, uint32_t id, Res *s) {
    static const struct wl_data_device_interface ops = {drag, dselect, del};
    IMPL(NEW(wl_data_device, wl_resource_get_version(r)), ops, NULL, NULL);
}

static void bind_data(BIND) {
    static const struct wl_data_device_manager_interface ops = {dsrc, ddev};
    IMPL(NEW(wl_data_device_manager, v), ops, NULL, NULL);
}

static void sub(REQ, uint32_t id, Res *a, Res *b) {
    static const struct wl_subsurface_interface ops = {del,      ignore_ii, ignore_r,
                                                       ignore_r, ignore,    ignore};
    IMPL(NEW(wl_subsurface, 1), ops, NULL, NULL);
}

static void bind_sub(BIND) {
    static const struct wl_subcompositor_interface ops = {del, sub};
    IMPL(NEW(wl_subcompositor, v), ops, NULL, NULL);
}

int compositor_start(int w, int h) {
    winw = w;
    winh = h;
    keyfd = open("/etc/us.xkb", O_RDONLY | O_CLOEXEC);
    if (keyfd < 0)
        return -1;
    keylen = lseek(keyfd, 0, SEEK_END);
    lseek(keyfd, 0, 0);
    display = wl_display_create();
    if (!display)
        return -1;
    loop = wl_display_get_event_loop(display);
    if (wl_display_init_shm(display) < 0)
        return -1;
#define REG(t, v, fn) wl_global_create(display, &t##_interface, v, NULL, fn)
    REG(wl_compositor, 4, bind_compositor);
    REG(wl_output, 3, bind_output);
    REG(wl_seat, 5, bind_seat);
    REG(xdg_wm_base, 1, bind_shell);
    REG(wl_data_device_manager, 3, bind_data);
    REG(wl_subcompositor, 1, bind_sub);
    if (wl_display_add_socket(display, "dawn-0") < 0)
        return -1;
    return wl_event_loop_get_fd(loop);
}

void compositor_step(void) {
    wl_event_loop_dispatch(loop, 0);
    wl_display_flush_clients(display);
}
