/* JiMing's native visual vocabulary. Coordinates are in logical pixels. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <jpeglib.h>
#include <pango/pangocairo.h>
#include "dawn.h"
cairo_t *cr;
cairo_surface_t *back, *blur;
static cairo_surface_t *picture;
static PangoLayout *layout;
static PangoFontDescription *face;
#define RGB(c) (((c) >> 16) & 255) / 255., (((c) >> 8) & 255) / 255., ((c) & 255) / 255.
#define M(x, y) cairo_move_to(cr, x, y)
#define L(x, y) cairo_line_to(cr, x, y)
#define C(x1, y1, x2, y2, x, y) cairo_curve_to(cr, x1, y1, x2, y2, x, y)
#define A(x, y, r, b, e) cairo_arc(cr, x, y, r, b, e)
#define F() cairo_fill(cr)
#define S() cairo_stroke(cr)
#define closepath() cairo_close_path(cr)
#define stroke(w) cairo_set_line_width(cr, w)
#define pix(x, y) ((x) + (y) * W)
#define PI M_PI

void source(int c, double a) {
    cairo_set_source_rgba(cr, RGB(c), a);
}

void grad(double y, double h, int top, int bottom, double a) {
    cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + h);
    cairo_pattern_add_color_stop_rgba(p, 0, RGB(top), a);
    cairo_pattern_add_color_stop_rgba(p, 1, RGB(bottom), a);
    cairo_set_source(cr, p);
    cairo_pattern_destroy(p);
}

void fill(int x, int y, int w, int h, int color, double a) {
    source(color, a);
    cairo_rectangle(cr, x, y, w, h);
    F();
}

void roundpath(double x, double y, double w, double h, double r) {
    r = MIN(MIN(w, h) / 2, r);
    cairo_new_sub_path(cr);
    A(x + w - r, y + r, r, -PI / 2, 0);
    A(x + w - r, y + h - r, r, 0, PI / 2);
    A(x + r, y + h - r, r, PI / 2, PI);
    A(x + r, y + r, r, PI, PI * 1.5);
    closepath();
}

void box(double x, double y, double w, double h, double r, int c, double a) {
    if (w < 1 || h < 1)
        return;
    source(c, a);
    roundpath(x, y, w, h, r);
    F();
}

void edge(double x, double y, double w, double h, double r, int c, double a) {
    source(c, a);
    roundpath(x + .5, y + .5, w - 1, h - 1, r);
    stroke(1);
    S();
}

void glass(int x, int y, int w, int h, int r, int color, double a) {
    cairo_save(cr);
    roundpath(x, y, w, h, r);
    cairo_clip(cr);
    cairo_set_source_surface(cr, blur, 0, 0);
    cairo_paint(cr);
    source(color, a);
    cairo_paint(cr);
    cairo_restore(cr);
    edge(x, y, w, h, r, WHITE, .31);
}

void circle(double x, double y, double r, int c, double a) {
    source(c, a);
    A(x, y, r, 0, 2 * PI);
    F();
}

void bar(double x, double y, double xx, double yy, double weight, int c, double a) {
    source(c, a);
    M(x, y);
    L(xx, yy);
    stroke(weight);
    S();
}

void shadow(int x, int y, int w, int h, int r) {
    for (int b = 19; b >= 1; b -= 2)
        box(x - b, y - b + 10, w + 2 * b, h + 2 * b, r + b, 0x081b30, .012 + .004 * (20 - b));
}

static void font(int sz, int weight) {
    pango_font_description_set_absolute_size(face, sz * PANGO_SCALE);
    pango_font_description_set_weight(face, weight);
    pango_layout_set_font_description(layout, face);
}

int label(int x, int y, int width, int size, int weight, int color, const char *str) {
    if (!str || !*str || width == 0)
        return 0;
    int w, h;
    font(size, weight);
    pango_layout_set_width(layout, width < 0 ? -1 : width * PANGO_SCALE);
    pango_layout_set_height(layout, -1);
    pango_layout_set_single_paragraph_mode(layout, 1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_text(layout, str, -1);
    pango_layout_get_pixel_size(layout, &w, &h);
    source(color, 1);
    M(x, y - h / 2);
    pango_cairo_show_layout(cr, layout);
    return w;
}

void center(int x, int y, int size, int weight, int color, const char *str) {
    int w, h;
    font(size, weight);
    pango_layout_set_width(layout, -1);
    pango_layout_set_single_paragraph_mode(layout, 1);
    pango_layout_set_text(layout, str, -1);
    pango_layout_get_pixel_size(layout, &w, &h);
    source(color, 1);
    M(x - w / 2, y - h / 2);
    pango_cairo_show_layout(cr, layout);
}

void paragraph(int x, int y, int w, int h, int size, int color, const char *text, int pos) {
    font(size, 400);
    pango_layout_set_width(layout, w * PANGO_SCALE);
    pango_layout_set_height(layout, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_single_paragraph_mode(layout, 0);
    pango_layout_set_spacing(layout, 6 * PANGO_SCALE);
    pango_layout_set_text(layout, text, -1);
    PangoRectangle a;
    int offset = 0;
    if (pos >= 0) {
        pango_layout_get_cursor_pos(layout, pos, &a, NULL);
        offset = MAX(0, (a.y + a.height) / PANGO_SCALE - h);
    }
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w + 2, h + 1);
    cairo_clip(cr);
    M(x, y - offset);
    source(color, 1);
    pango_cairo_show_layout(cr, layout);
    if (pos >= 0)
        fill(x + a.x / PANGO_SCALE, y + a.y / PANGO_SCALE - offset, 2, a.height / PANGO_SCALE, TEAL, 1);
    cairo_restore(cr);
    pango_layout_set_spacing(layout, 0);
}

static cairo_surface_t *decode(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    struct jpeg_decompress_struct j;
    struct jpeg_error_mgr err;
    j.err = jpeg_std_error(&err);
    jpeg_create_decompress(&j);
    jpeg_stdio_src(&j, f);
    jpeg_read_header(&j, TRUE);
    j.out_color_space = JCS_EXT_BGRX;
    jpeg_start_decompress(&j);
    int w = j.output_width, h = j.output_height;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    unsigned char *p = cairo_image_surface_get_data(surface);
    while (j.output_scanline < j.output_height) {
        JSAMPROW ptr = p + j.output_scanline * w * 4;
        jpeg_read_scanlines(&j, &ptr, 1);
    }
    jpeg_finish_decompress(&j);
    jpeg_destroy_decompress(&j);
    fclose(f);
    cairo_surface_mark_dirty(surface);
    return surface;
}

void render_init(void) {
    layout = pango_cairo_create_layout(cr);
    face = pango_font_description_from_string("Inter");
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    picture = decode("/system/first-light.jpg");
    back = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    blur = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    wallpaper();
}

void wallpaper(void) {
    cairo_t *save = cr;
    cr = cairo_create(back);
    if (picture) {
        int w = cairo_image_surface_get_width(picture), h = cairo_image_surface_get_height(picture);
        double z = MAX(W / (double)w, H / (double)h);
        cairo_save(cr);
        cairo_translate(cr, (W - w * z) / 2, (H - h * z) / 2);
        cairo_scale(cr, z, z);
        cairo_set_source_surface(cr, picture, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    } else
        fill(0, 0, W, H, 0x136882, 1);
    if (night)
        fill(0, 0, W, H, 0x00122b, .53);
    grad(0, H * .37, 0x082446, 0x204266, .0);
    cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, H * .34);
    cairo_pattern_add_color_stop_rgba(p, 0, .018, .10, .21, .45);
    cairo_pattern_add_color_stop_rgba(p, 1, .01, .12, .2, 0);
    cairo_rectangle(cr, 0, 0, W, H * .34);
    cairo_set_source(cr, p);
    F();
    cairo_pattern_destroy(p);
    cairo_destroy(cr);
    cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W / 20, H / 20);
    cr = cairo_create(t);
    cairo_scale(cr, (double)(W / 20) / W, (double)(H / 20) / H);
    cairo_set_source_surface(cr, back, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_destroy(cr);
    cr = cairo_create(blur);
    cairo_scale(cr, (double)W / (W / 20), (double)H / (H / 20));
    cairo_set_source_surface(cr, t, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(t);
    cr = save;
}

void emblem(int x, int y, int sz, int on) {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, sz / 32., sz / 32.);
    source(on ? WHITE : 0xffac49, 1);
    A(16, 16, 10, PI, PI * 2);
    closepath();
    F();
    bar(2, 19, 30, 19, 2.6, on ? WHITE : 0x22a797, 1);
    bar(6, 24, 24, 24, 2.6, on ? WHITE : TEAL, 1);
    bar(14, 29, 18, 29, 2.4, on ? WHITE : 0x136f82, 1);
    cairo_restore(cr);
}

void icon(int kind, int x, int y, int sz, int col) {
    cairo_new_path(cr);
    cairo_save(cr);
    cairo_translate(cr, x - sz / 2., y - sz / 2.);
    cairo_scale(cr, sz / 24., sz / 24.);
    stroke(1.85);
    source(col, 1);
    switch (kind) {
        case CHEVLEFT:
        case CHEVRIGHT:
            if (kind == CHEVRIGHT) {
                cairo_translate(cr, 24, 0);
                cairo_scale(cr, -1, 1);
            }
            M(15, 5);
            L(8, 12);
            L(15, 19);
            break;
        case RELOAD:
            A(12, 12, 8, -.35, 1.75 * PI);
            L(18, 3);
            M(18, 3);
            L(18, 8);
            L(13, 8);
            break;
        case HOUSE:
            M(3, 11);
            L(12, 3);
            L(21, 11);
            L(20, 11);
            L(20, 20);
            L(14, 20);
            L(14, 14);
            L(10, 14);
            L(10, 20);
            L(4, 20);
            L(4, 11);
            break;
        case HEART:
            M(12, 20);
            C(1, 14, 0, 7, 6, 5);
            C(9, 4, 11, 6, 12, 7);
            C(19, 0, 28, 10, 12, 20);
            closepath();
            break;
        case BOOKMARKS:
            M(6, 21);
            L(6, 5);
            C(6, 2, 18, 2, 18, 5);
            L(18, 21);
            L(12, 17);
            closepath();
            break;
        case DOTS:
            for (int i = 0; i < 3; i++)
                circle(5 + i * 7, 12, 1.7, col, 1);
            break;
        case SEARCH:
            A(10.5, 10.5, 7, 0, 2 * PI);
            M(16, 16);
            L(21, 21);
            break;
        case CROSS:
            M(5, 5);
            L(19, 19);
            M(19, 5);
            L(5, 19);
            break;
        case EXPAND:
            M(9, 4);
            L(4, 4);
            L(4, 9);
            M(15, 20);
            L(20, 20);
            L(20, 15);
            M(15, 4);
            L(20, 4);
            L(20, 9);
            M(4, 15);
            L(4, 20);
            L(9, 20);
            break;
        case ZOOM:
            roundpath(4, 5, 16, 14, 2);
            break;
        case RESTORE:
            roundpath(4, 8, 12, 12, 2);
            M(9, 5);
            L(9, 4);
            L(20, 4);
            L(20, 15);
            L(19, 15);
            break;
        case FOLD:
        case MINUS:
            M(5, 12);
            L(19, 12);
            break;
        case WIRED:
            roundpath(3, 4, 18, 13, 2);
            M(12, 17);
            L(12, 21);
            M(8, 21);
            L(16, 21);
            M(7, 11);
            L(10, 11);
            L(12, 8);
            L(14, 13);
            L(16, 11);
            L(18, 11);
            break;
        case AUDIO:
        case SILENT:
            M(3, 9);
            L(7, 9);
            L(12, 5);
            L(12, 19);
            L(7, 15);
            L(3, 15);
            closepath();
            F();
            if (kind == AUDIO) {
                A(12, 12, 5, -.7, .7);
                S();
                A(12, 12, 9, -.8, .8);
            } else {
                M(16, 10);
                L(21, 15);
                M(21, 10);
                L(16, 15);
            }
            break;
        case POWER:
            A(12, 13, 8, -1.04, 4.2);
            M(12, 3);
            L(12, 12);
            break;
        case SUN:
            A(12, 12, 4, 0, 2 * PI);
            for (int i = 0; i < 8; i++) {
                cairo_translate(cr, 12, 12);
                cairo_rotate(cr, PI / 4);
                cairo_translate(cr, -12, -12);
                M(12, 2);
                L(12, 4);
            }
            break;
        case MOON:
            M(10, 3);
            C(-1, 6, 3, 25, 16, 20);
            C(18, 19, 20, 17, 21, 15);
            C(12, 17, 8, 10, 10, 3);
            break;
        case LOCK:
            roundpath(5, 10, 14, 11, 2);
            M(8, 10);
            A(12, 7, 4, PI, PI * 2);
            L(16, 10);
            M(12, 14);
            L(12, 17);
            break;
        case PLUS:
            M(4, 12);
            L(20, 12);
            M(12, 4);
            L(12, 20);
            break;
        case HAMBURGER:
        case LIST:
            for (int i = 6; i < 20; i += 6) {
                M(4, i);
                L(20, i);
            }
            break;
        case CHECK:
        case TICK:
            M(4, 12);
            L(10, 18);
            L(20, 6);
            break;
        case PENCIL:
            M(4, 20);
            L(5, 15);
            L(17, 3);
            L(21, 7);
            L(9, 19);
            closepath();
            M(14, 6);
            L(18, 10);
            break;
        case TRASH:
            M(4, 6);
            L(20, 6);
            M(9, 3);
            L(15, 3);
            M(6, 7);
            L(7, 21);
            L(17, 21);
            L(18, 7);
            M(10, 10);
            L(10, 17);
            M(14, 10);
            L(14, 17);
            break;
        case DOWNLOAD:
            M(4, 16);
            L(4, 20);
            L(20, 20);
            L(20, 16);
            M(12, 3);
            L(12, 15);
            M(7, 10);
            L(12, 15);
            L(17, 10);
            break;
        case ARROW:
            M(5, 19);
            L(18, 6);
            M(8, 6);
            L(18, 6);
            L(18, 16);
            break;
        case ARROWUP:
            M(5, 12);
            L(12, 5);
            L(19, 12);
            M(12, 5);
            L(12, 20);
            break;
        case GLOBE:
            A(12, 12, 9, 0, 2 * PI);
            M(3, 12);
            L(21, 12);
            M(12, 3);
            C(6, 10, 6, 14, 12, 21);
            C(18, 14, 18, 10, 12, 3);
            break;
        case CLOCK:
            A(12, 12, 9, 0, 2 * PI);
            M(12, 6);
            L(12, 12);
            L(16, 14);
            break;
        case PLAYER:
            M(8, 5);
            L(19, 12);
            L(8, 19);
            closepath();
            F();
            break;
        case INFO:
            A(12, 12, 9, 0, PI * 2);
            M(12, 11);
            L(12, 16);
            M(12, 7);
            L(12, 7.2);
            break;
        case TILES:
            for (int i = 0; i < 4; i++)
                roundpath(3 + (i % 2) * 10, 3 + i / 2 * 10, 7, 7, 1);
            break;
        case STOP:
            roundpath(4, 4, 16, 16, 4);
            F();
            break;
        case FOLDER:
            M(3, 19);
            L(3, 5);
            L(10, 5);
            L(12, 8);
            L(21, 8);
            L(21, 19);
            closepath();
            M(3, 10);
            L(21, 10);
            break;
        case DESK:
            roundpath(2, 4, 20, 15, 2);
            M(8, 21);
            L(16, 21);
            M(8, 15);
            L(16, 15);
            break;
        case NETWORK:
            M(6, 16);
            L(12, 8);
            L(18, 16);
            closepath();
            S();
            circle(6, 16, 3, col, 1);
            circle(18, 16, 3, col, 1);
            circle(12, 7, 3, col, 1);
            break;
        case KEY:
            roundpath(2, 5, 20, 14, 2);
            M(7, 15);
            L(17, 15);
            for (int i = 0; i < 4; i++) {
                M(6 + i * 4, 10);
                L(6 + i * 4, 10.4);
            }
            break;
    }
    S();
    cairo_restore(cr);
}

void tile(int app, int x, int y, int size) {
    int t[] = {0x2b5b83, 0x54e9ed, 0xffd572, 0xcc91ff, 0xffe786, 0x425676, 0xbed1e6, 0x52dab8};
    int b[] = {0x0a253f, 0x075cdc, 0xff883d, 0x7632db, 0xffbe35, 0x121e36, 0x64819f, 0x009c94};
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / 64., size / 64.);
    box(0, 3, 64, 64, 16, 0x061a2d, .16);
    grad(0, 64, t[app], b[app], 1);
    roundpath(0, 0, 64, 64, 16);
    F();
    edge(0, 0, 64, 64, 16, WHITE, .42);
    switch (app) {
        case WEB:
            circle(32, 32, 24, WHITE, .23);
            circle(32, 32, 21, 0x1268bd, .72);
            circle(32, 32, 19, 0x094795, .19);
            source(WHITE, .65);
            stroke(.85);
            A(32, 32, 21, 0, PI * 2);
            S();
            for (int i = 0; i < 16; i++) {
                cairo_translate(cr, 32, 32);
                cairo_rotate(cr, PI / 8);
                cairo_translate(cr, -32, -32);
                bar(32, 13.7, 32, i % 4 == 3 ? 16.5 : 15.2, 1.3, WHITE, .8);
            }
            cairo_translate(cr, 32, 32);
            cairo_rotate(cr, .71);
            source(0xff6b54, 1);
            M(0, -22);
            L(6, 0);
            L(-6, 0);
            closepath();
            F();
            source(WHITE, 1);
            M(0, 22);
            L(6, 0);
            L(-6, 0);
            closepath();
            F();
            circle(0, 0, 3, WHITE, 1);
            circle(0, 0, 1.6, 0x1c639e, 1);
            break;
        case FILES:
            box(9, 15, 23, 17, 4, 0xb45725, .65);
            box(9, 19, 46, 30, 5, 0xb45725, .63);
            box(13, 21, 38, 18, 3, 0xffd7aa, 1);
            box(13, 24, 38, 17, 3, WHITE, 1);
            grad(26, 25, 0xfffae4, 0xffde83, 1);
            roundpath(8, 26, 48, 25, 5);
            F();
            bar(36, 44, 49, 44, 2.6, 0xe29138, 1);
            break;
        case MOVIE:
            for (int i = 0; i < 3; i++) {
                source(WHITE, .26 + i * .32);
                M(16 + i * 5, 14);
                C(18 + i * 5, 12, 19 + i * 5, 13, 21 + i * 5, 14);
                L(46 + i * 5, 29);
                C(49 + i * 5, 31, 49 + i * 5, 33, 46 + i * 5, 35);
                L(21 + i * 5, 50);
                C(17 + i * 5, 53, 15 + i * 5, 50, 15 + i * 5, 47);
                L(15 + i * 5, 17);
                F();
            }
            break;
        case NOTE:
            box(9, 12, 46, 43, 6, WHITE, 1);
            box(9, 10, 46, 14, 5, 0xfff8da, 1);
            for (int i = 0; i < 3; i++)
                bar(17, 30 + i * 8, i == 2 ? 35 : 47, 30 + i * 8, 2.6, 0xc48f31, .69);
            for (int i = 0; i < 3; i++)
                bar(20 + i * 12, 9, 20 + i * 12, 16, 4, 0xad7219, .9);
            break;
        case BOARD:
            box(9, 14, 46, 39, 9, WHITE, 1);
            box(17, 23, 16, 3, 1.5, 0x7ca9bd, .75);
            box(17, 30, 10, 3, 1.5, 0x7ca9bd, .75);
            bar(18, 43, 26, 41, 3, 0x208e86, 1);
            source(0xf79443, 1);
            M(26, 43);
            L(29, 33);
            L(50, 10);
            L(57, 17);
            L(36, 40);
            closepath();
            F();
            bar(46, 14, 53, 21, 2.5, WHITE, 1);
            break;
        case METER:
            for (int j = 12; j <= 52; j += 10) {
                bar(9, j, 55, j, .7, WHITE, .16);
                bar(j, 9, j, 55, .7, WHITE, .16);
            }
            source(0x59f3c6, 1);
            stroke(3.4);
            M(8, 34);
            L(18, 34);
            L(23, 26);
            L(29, 45);
            L(37, 18);
            L(42, 34);
            L(55, 34);
            S();
            circle(54, 34, 3, WHITE, 1);
            break;
        case PREF:
            for (int i = 0; i < 8; i++) {
                cairo_translate(cr, 32, 32);
                cairo_rotate(cr, PI / 4);
                cairo_translate(cr, -32, -32);
                box(27, 7, 10, 12, 2, WHITE, 1);
            }
            circle(32, 32, 20, WHITE, 1);
            circle(32, 32, 12, 0x486687, 1);
            circle(32, 32, 8, 0xaac1d6, 1);
            break;
        default:
            emblem(8, 8, 48, 0);
    }
    cairo_restore(cr);
}

void pointer(int x, int y, int type) {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    M(1, 1);
    L(2, 24);
    L(8, 18);
    L(13, 28);
    L(18, 25.5);
    L(13, 16);
    L(22, 16);
    closepath();
    source(WHITE, 1);
    stroke(3);
    cairo_stroke_preserve(cr);
    source(0x102033, 1);
    F();
    cairo_restore(cr);
}
