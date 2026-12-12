#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include <cairo.h>
#include "jm.h"
#include "sail.h"
#include "surface.h"

enum App { SKY, WEB, FILES, MOVIE, NOTE, METER, PREF, BOARD, NAPP };

enum {
    CHEVLEFT,
    CHEVRIGHT,
    RELOAD,
    HOUSE,
    HEART,
    DOTS,
    SEARCH,
    CROSS,
    ZOOM,
    FOLD,
    WIRED,
    AUDIO,
    SILENT,
    POWER,
    SUN,
    LOCK,
    PLUS,
    HAMBURGER,
    CHECK,
    PENCIL,
    TRASH,
    DOWNLOAD,
    TICK,
    ARROW,
    BOLT,
    GLOBE,
    CLOCK,
    LIST,
    MOON,
    PLAYER,
    INFO,
    TILES,
    STOP,
    BOOKMARKS,
    EXPAND,
    COPY,
    BRIGHT,
    DESK,
    RESTORE,
    ARROWUP,
    FOLDER,
    KEY,
    NETWORK,
    CAMERA,
    MINUS
};

#define INK 0x142535
#define SUB 0x577085
#define FAINT 0xe4ecf1
#define PAPER 0xf9fbfd
#define WHITE 0xffffff
#define TEAL 0x087f81
#define PALE 0xd9f0ee
#define GOLD 0xffbc60
#define RED 0xdd594e
#define BLUE 0x297bdf
#define HOME "/home/sky"
#define SMALL 13
#define SH 36
#define DOCK 84
#define BHEAD 88
#define HEAD 54
#undef MIN
#undef MAX
#undef CLAMP
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(x, l, r) MIN(MAX((x), (l)), (r))
#define LEN(a) ((int)(sizeof(a) / sizeof(*a)))

typedef struct {
    int x, y, w, h;
    bool exists, hidden, big;
} Window;

typedef struct {
    char label[100], url[1400];
} Mark;

typedef struct {
    int pos, limit;
    bool select;
    char *buf;
} Input;

extern int W, H, mx, my, front, popup, hover, edit, section, zoom, progress, nav, volume;
extern bool full, muted, has_audio, night, dirty, verified_tls;
extern char title[], address[], warning[], note[], doc[], toast[], *names[];
extern struct jm_info status;
extern struct tm current;
extern Window wins[];
extern Mark marks[];
extern int nmarks;
extern Input line;
extern cairo_t *cr;
extern cairo_surface_t *back, *blur;
uint64_t tick(void);
void render_init(void);
void wallpaper(void);
void source(int color, double a);
void grad(double y, double h, int top, int bottom, double a);
void fill(int x, int y, int w, int h, int color, double a);
void roundpath(double x, double y, double w, double h, double r);
void glass(int x, int y, int w, int h, int r, int color, double a);
void box(double x, double y, double w, double h, double radius, int color, double a);
void edge(double x, double y, double w, double h, double radius, int color, double a);
void circle(double x, double y, double r, int color, double a);
void bar(double x, double y, double xx, double yy, double weight, int color, double a);
int label(int x, int y, int width, int size, int wt, int color, const char *str);
void center(int x, int y, int sz, int w, int color, const char *str);
void paragraph(int x, int y, int w, int h, int size, int color, const char *text, int selected);
void emblem(int x, int y, int size, int on);
void icon(int name, int x, int y, int sz, int color);
void tile(int kind, int x, int y, int sz);
void shadow(int x, int y, int w, int h, int r);
void pointer(int x, int y, int type);

enum Action {
    NO,
    IME_TOGGLE,
    IME_PICK,
    OPEN,
    TOP,
    CLOSE,
    HIDE,
    GROW,
    DRAG,
    CONTEXT,
    ADDRESS,
    CONTENT,
    COMMAND,
    MARK,
    BOOK,
    GO_MARK,
    UNMARK,
    SETVOL,
    TOGGLE_NIGHT,
    TOGGLE_MUTE,
    POWER_OFF,
    REBOOT,
    DESKTOP,
    GO_HOME,
    GO_MEDIA,
    GO_ITEM,
    REMOVE,
    WRITE_NEW,
    SAVE,
    DOCUMENT,
    NAME,
    RENAME,
    CHANGE_ZOOM,
    FULLSCREEN,
    LINK,
    SIDE,
    VIEWFOLDER,
    WEBMENU,
    WEBFIND,
    OPEN_DOC,
    NEWNOTE
};

enum Menu {
    APPMENU = 1,
    NETMENU,
    AUDIOMENU,
    CLOCKMENU,
    BOOKMENU,
    ZOOMMENU,
    POWERMENU,
    DIALOG,
    DANGER,
    FINDMENU
};

enum Focus { BLUR, URLBOX, NOTEPAD, FILENAME, FINDPAGE };

typedef struct {
    int x, y, w, h, act, value;
} Spot;

typedef struct {
    char name[256];
    long size;
    int kind;
} Entry;

extern Entry contents[];
extern Spot hits[];
extern int count_hits, levels[], nlevels, nentry, selected, scroll, dragging, dirtyfile, dialog_mode;
extern char filename[], findtext[], clipboard[], *folders[];
void draw_ui(void);
void draw_client(int id);

static inline bool uses_webkit(int id) {
    return id == WEB || id == MOVIE || id == BOARD;
}

static inline int client_top(int id) {
    return (full && id == front) ? 0 : id == WEB ? BHEAD : HEAD;
}

extern int channels[NAPP];
extern char client_names[NAPP][256];
Spot hit(int x, int y);
void add(int x, int y, int w, int h, int act, int v);
void say(const char *s);
void list(int folder);
void action(int, int);
void keyboard(int k, int down);
void update_browser(void);
void browse(const char *uri);
void activate(int id);
void focus(int kind);
void save_notes(void);
void send_cmd(int op, int val, const char *text);
void mouse_event(struct jm_event e);
int present_bookmark(void);
void show_time(void);

extern bool chinese;
void ime_init(void);
void ime_toggle(void);
void ime_cancel(void);
bool composing(void);
bool ime_key(int code, bool shift);
void ime_select(int index);
void ime_draw(void);
void commit_text(const char *text);
