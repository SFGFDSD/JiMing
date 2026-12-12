/* Dawn desktop: application lifetime, native window management and input. */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/time.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <glib.h>
#undef MIN
#undef MAX
#undef CLAMP
#include "dawn.h"

#define BILI "https://www.bilibili.com/"
#define DOCSIZE 65536
int W, H, mx, my, front, popup, hover, edit, section, zoom = 100, progress = 100, nav, volume = 80;
int levels[16], nlevels, nentry, selected = -1, scroll, dragging, dirtyfile, dialog_mode;
bool full, muted, has_audio, night, verified_tls, dirty = true;
char title[1024], address[2048], location[2048], warning[512], note[DOCSIZE], doc[256], toast[130],
    filename[256], findtext[256], clipboard[DOCSIZE];
char *names[] = {"桌面", "云帆浏览器", "文件", "放映室", "便笺", "系统监视器", "系统设置", "白板"};
char *folders[] = {"我的文件", "本地媒体", "网站书签"};
struct jm_info status;
struct tm current;
Window wins[NAPP];
Mark marks[10];
int nmarks;
Entry contents[128];
Input line;
static int fb, keys, wl_fd, children[NAPP], buttons, dx, dy, slidex, slidew, shift, ctrl, alt, caps,
    lastvol = 80, cursor_dirty;
static uint64_t until, last_click;
static Window last[NAPP], before_full;
static int shown[NAPP];
int channels[NAPP];
char client_names[NAPP][256];
static unsigned char *pixels, *screen;
static cairo_surface_t *surface, *cursor_layer;
static int cx = -1, cy = -1;

uint64_t tick(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ul + t.tv_nsec / 1000000;
}

void say(const char *s) {
    g_strlcpy(toast, s, sizeof(toast));
    until = tick() + 2350;
    dirty = true;
}

void show_time(void) {
    time_t t = time(NULL);
    localtime_r(&t, &current);
}

static bool save(const char *file, const void *buf, size_t n) {
    char p[512];
    snprintf(p, sizeof(p), "%s.saving", file);
    int f = open(p, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (f < 0)
        return false;
    bool ok = write(f, buf, n) == (ssize_t)n && fsync(f) == 0;
    close(f);
    if (ok)
        ok = !rename(p, file);
    if (!ok)
        unlink(p);
    return ok;
}

static void write_settings(void) {
    int v[] = {night, volume};
    save(HOME "/.dawn", v, sizeof(v));
}

static void setvol(int v) {
    volume = CLAMP(v, 0, 100);
    if (volume)
        lastvol = volume;
    ioctl(fb, JM_VOLUME, volume);
    dirty = true;
}

static void write_marks(void) {
    save(HOME "/.marks", marks, nmarks * sizeof(Mark));
    if (wins[FILES].exists && section == 2)
        list(2);
}

static void preferences(void) {
    int f = open(HOME "/.dawn", O_RDONLY);
    int v[2];
    if (f >= 0) {
        if (read(f, v, sizeof(v)) == sizeof(v)) {
            night = !!v[0];
            setvol(v[1]);
        }
        close(f);
    }
    f = open(HOME "/.marks", O_RDONLY);
    if (f >= 0) {
        ssize_t bytes = read(f, marks, sizeof(marks));
        nmarks = bytes > 0 ? bytes / (int)sizeof(Mark) : 0;
        close(f);
        for (int i = 0; i < nmarks; i++) {
            marks[i].label[99] = 0;
            marks[i].url[1399] = 0;
        }
    } else {
        marks[nmarks++] = (Mark){"哔哩哔哩", BILI};
        marks[nmarks++] =
            (Mark){"泰山日出 · 哔哩哔哩", "https://www.bilibili.com/zh-Hans/video/BV1Gs411M7V9/"};
        marks[nmarks++] = (Mark){"WebKit", "https://webkit.org/"};
        marks[nmarks++] = (Mark){"维基百科", "https://zh.wikipedia.org/"};
    }
}

int present_bookmark(void) {
    for (int i = 0; i < nmarks; i++)
        if (!strcmp(marks[i].url, location))
            return i;
    return -1;
}

static void send_to(int app, int op, int val, const char *text) {
    int port = channels[app];
    if (port < 0)
        return;
    struct sail_msg msg = {op, val, ""};
    if (text)
        g_strlcpy(msg.text, text, sizeof(msg.text));
    send(port, &msg, 9 + strlen(msg.text), MSG_NOSIGNAL | MSG_DONTWAIT);
}

void send_cmd(int op, int val, const char *text) {
    send_to(WEB, op, val, text);
}

static void size_client(int id) {
    Window t = wins[id];
    if (t.exists && uses_webkit(id))
        compositor_resize(id, t.w, t.h - client_top(id));
}

static void fullscreen(int b) {
    if (!!b == full || !uses_webkit(front) || !wins[front].exists)
        return;
    if (b) {
        before_full = wins[front];
        wins[front] = (Window){0, 0, W, H, true, false, true};
    } else
        wins[front] = before_full;
    full = !!b;
    size_client(front);
    dirty = true;
}

static void change_size(int id) {
    Window *t = wins + id;
    if (full || id == 0)
        return;
    if (t->big)
        *t = last[id];
    else {
        last[id] = *t;
        *t = (Window){0, SH, W, H - SH, true, false, true};
    }
    size_client(id);
    dirty = true;
}

static void show_top(void) {
    front = 0;
    for (int i = nlevels - 1; i >= 0; i--) {
        int id = levels[i];
        if (wins[id].exists && !wins[id].hidden) {
            front = id;
            break;
        }
    }
    compositor_focus(uses_webkit(front) ? front : 0);
    dirty = true;
}

static void remove_level(int id) {
    for (int i = 0; i < nlevels; i++)
        if (levels[i] == id) {
            memmove(levels + i, levels + i + 1, sizeof(int) * (--nlevels - i));
            break;
        }
}

void focus(int kind) {
    ime_cancel();
    if (edit == URLBOX && kind != URLBOX)
        g_strlcpy(address, location, sizeof(address));
    if (edit == FINDPAGE && kind != FINDPAGE && popup != FINDMENU)
        send_cmd(SAIL_FIND, 0, "");
    edit = kind;
    char *b = kind == URLBOX     ? address
              : kind == NOTEPAD  ? note
              : kind == FILENAME ? filename
              : kind == FINDPAGE ? findtext
                                 : NULL;
    line = (Input){b ? (int)strlen(b) : 0,
                   kind == URLBOX    ? 2047
                   : kind == NOTEPAD ? DOCSIZE - 1
                                     : 255,
                   kind != NOTEPAD, b};
    compositor_focus(uses_webkit(front) && !kind && !popup ? front : 0);
    dirty = true;
}

void activate(int id) {
    if (!id || id >= NAPP)
        return;
    if (id != front && full)
        fullscreen(0);
    popup = 0;
    Window *t = wins + id;
    int h = H - SH - DOCK - 38, w = W - 80;
    bool init = !t->exists;
    if (init) {
        if (id == FILES) {
            w = MIN(740, w);
            h = MIN(480, h);
        } else if (id == NOTE) {
            w = MIN(658, w);
            h = MIN(510, h);
        } else if (id == METER) {
            w = MIN(570, w);
            h = MIN(468, h);
        } else if (id == PREF) {
            w = MIN(495, w);
            h = MIN(489, h);
        }
        if (id == WEB) {
            w = MIN(w, 1350);
            h = H - SH - 125;
        } else if (id == MOVIE) {
            w = MIN(w, 948);
            h = MIN(h, 638);
        } else if (id == BOARD) {
            w = MIN(w, 952);
            h = MIN(h, 582);
        }
        *t = (Window){(W - w) / 2, SH + MAX(7, (H - SH - DOCK - 18 - h) / 2), w, h, true, false, false};
        size_client(id);
        if (id == WEB && W < 1100)
            change_size(id);
        if (id == FILES)
            list(section);
    }
    t->hidden = false;
    remove_level(id);
    levels[nlevels++] = id;
    front = id;
    focus(id == NOTE ? NOTEPAD : 0);
    dirty = true;
}

/* Independent control sockets are kept out of the other clients on exec.
 * Each WebKit UI process owns one xdg_toplevel and its shell slot. */
static void drop_client(int id) {
    if (channels[id] >= 0)
        close(channels[id]);
    channels[id] = -1;
    children[id] = -1;
    shown[id] = 0;
    client_names[id][0] = 0;
    compositor_track(id, 0);
    if (id == WEB) {
        verified_tls = false;
        has_audio = false;
        progress = 100;
        *title = 0;
    }
    if (front == id)
        fullscreen(0);
    dirty = true;
}

static void close_app(int id) {
    if (uses_webkit(id)) {
        send_to(id, SAIL_EXIT, 0, NULL);
        drop_client(id);
    }
    if (id == NOTE && dirtyfile) {
        save_notes();
        if (dirtyfile)
            return;
    }
    remove_level(id);
    wins[id].exists = false;
    show_top();
    focus(front == NOTE ? NOTEPAD : 0);
}

static void open_page(int id, const char *uri) {
    char url[2048];
    g_strlcpy(url, uri, sizeof(url));
    activate(id);
    if (id == WEB) {
        verified_tls = false;
        *warning = 0;
        progress = 2;
        g_strlcpy(location, url, sizeof(location));
        g_strlcpy(address, location, sizeof(address));
    }
    if (channels[id] >= 0) {
        send_to(id, SAIL_GO, 0, url);
        return;
    }
    if (id == WEB) {
        zoom = 100;
        nav = 0;
        muted = false;
    }
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds)) {
        say("无法建立通信");
        return;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    int pid = fork();
    if (!pid) {
        char p[20];
        snprintf(p, sizeof(p), "%d", fds[1]);
        execl("/bin/sail", "/bin/sail", p, url,
              id == MOVIE   ? "cinema"
              : id == BOARD ? "ink"
                            : "sail",
              NULL);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) {
        close(fds[0]);
        say("应用进程启动失败");
        return;
    }
    children[id] = pid;
    channels[id] = fds[0];
    compositor_track(id, pid);
}

void browse(const char *uri) {
    if (uri && (!strcmp(uri, CINEMA) || g_str_has_prefix(uri, CINEMA "#")))
        open_page(MOVIE, uri);
    else if (uri && !strcmp(uri, WHITEBOARD))
        open_page(BOARD, uri);
    else
        open_page(WEB, uri && *uri ? uri : START_PAGE);
}

static void open_app(int id) {
    if (uses_webkit(id) && channels[id] < 0)
        open_page(id, id == WEB ? START_PAGE : id == MOVIE ? CINEMA : WHITEBOARD);
    else
        activate(id);
}

static void read_client(int id) {
    while (channels[id] >= 0) {
        struct sail_msg m = {0};
        int n = recv(channels[id], &m, sizeof(m) - 1, MSG_DONTWAIT);
        if (n < 0)
            break;
        if (n < 8) {
            drop_client(id);
            break;
        }
        if (m.op == SAIL_FULL) {
            if (front == id)
                fullscreen(m.value);
            continue;
        }
        if (m.op == SAIL_TITLE)
            g_strlcpy(client_names[id], m.text, sizeof(client_names[0]));
        if (id != WEB) {
            if (m.op == SAIL_ERROR)
                say("打开失败，可按 F5 重试");
            if (m.op == SAIL_TITLE)
                dirty = true;
            continue;
        }
        switch (m.op) {
            case SAIL_TITLE:
                g_strlcpy(title, m.text, sizeof(title));
                break;
            case SAIL_ADDRESS:
                if (m.text[0])
                    g_strlcpy(location, m.text, sizeof(location));
                if (edit != URLBOX)
                    g_strlcpy(address, location, sizeof(address));
                if (m.value == 0) {
                    *warning = 0;
                    verified_tls = false;
                }
                break;
            case SAIL_TLS:
                verified_tls = !!m.value;
                break;
            case SAIL_PROGRESS:
                progress = m.value;
                break;
            case SAIL_CAPS:
                nav = m.value;
                break;
            case SAIL_ERROR:
                if (!strstr(m.text, "Plug-in handled load") && !strstr(m.text, "interrupted by policy"))
                    g_strlcpy(warning, m.text, sizeof(warning));
                break;
            case SAIL_SOUND:
                has_audio = m.value;
                break;
            case SAIL_APP:
                if (!strcmp(m.text, CINEMA) || !strcmp(m.text, WHITEBOARD))
                    browse(m.text);
                break;
            case SAIL_SAVED:
                say("已下载到我的文件");
                *warning = 0;
                if (!popup)
                    list(section);
                break;
            case SAIL_DOWNLOAD_FAILED:
                say("下载失败，请检查网络和个人空间");
                break;
        }
        dirty = true;
    }
}

void update_browser(void) {
    for (int i = 1; i < NAPP; i++)
        if (channels[i] >= 0)
            read_client(i);
    int code, id;
    while ((id = waitpid(-1, &code, WNOHANG)) > 0)
        for (int i = 1; i < NAPP; i++)
            if (id == children[i])
                drop_client(i);
}

static int mediatype(const char *s) {
    const char *t = strrchr(s, '.');
    if (!t)
        return NOTE;
    const char *media[] = {".mp4", ".m4v", ".webm", ".mp3", ".wav", ".ogg", ".mov"};
    for (int i = 0; i < LEN(media); i++)
        if (!strcasecmp(t, media[i]))
            return MOVIE;
    if (!strcasecmp(t, ".txt") || !strcasecmp(t, ".md") || !strcasecmp(t, ".log"))
        return NOTE;
    const char *docs[] = {".png",  ".gif", ".jpg",  ".jpeg", ".svg", ".webp",
                          ".avif", ".htm", ".html", ".xml",  ".json"};
    for (int i = 0; i < LEN(docs); i++)
        if (!strcasecmp(t, docs[i]))
            return WEB;
    return FILES;
}

void list(int folder) {
    section = folder;
    scroll = 0;
    selected = -1;
    nentry = 0;
    dirty = true;
    if (folder == 2) {
        for (int i = 0; i < nmarks; i++) {
            g_strlcpy(contents[i].name, marks[i].label, sizeof(contents[i].name));
            contents[i].kind = WEB;
        }
        nentry = nmarks;
        return;
    }
    const char *path = section ? "/media" : HOME;
    DIR *d = opendir(path);
    if (!d)
        return;
    struct dirent *de;
    while (nentry < LEN(contents) && (de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        struct stat st;
        char file[512];
        snprintf(file, sizeof(file), "%s/%s", path, de->d_name);
        if (stat(file, &st) || !S_ISREG(st.st_mode))
            continue;
        Entry *e = contents + nentry++;
        g_strlcpy(e->name, de->d_name, sizeof(e->name));
        e->size = st.st_size;
        e->kind = mediatype(e->name);
    }
    closedir(d);
}

static void showdoc(int i) {
    if (i < 0 || i >= nentry)
        return;
    if (section == 2) {
        browse(marks[i].url);
        return;
    }
    Entry r = contents[i];
    if (r.kind == FILES) {
        say("已保存文件，暂无关联应用");
        return;
    }
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", section ? "/media" : HOME, r.name);
    if (r.kind == NOTE) {
        if (dirtyfile) {
            activate(NOTE);
            say("请先保存当前笔记");
            return;
        }
        if (r.size >= DOCSIZE) {
            say("文本超过 64 KiB");
            return;
        }
        FILE *f = fopen(p, "rb");
        if (!f) {
            say("文件无法读取");
            return;
        }
        int n = fread(note, 1, sizeof(note) - 1, f);
        note[n] = 0;
        fclose(f);
        if (!g_utf8_validate(note, n, NULL)) {
            note[0] = 0;
            say("文本不是 UTF-8");
            return;
        }
        g_strlcpy(doc, r.name, sizeof(doc));
        dirtyfile = 0;
        activate(NOTE);
    } else {
        gchar *link = g_filename_to_uri(p, NULL, NULL);
        if (!link)
            return;
        if (r.kind == MOVIE) {
            char *s = g_strconcat(CINEMA, "#", link, NULL);
            browse(s);
            g_free(s);
        } else
            browse(link);
        g_free(link);
    }
}

static void newdoc(void) {
    activate(NOTE);
    if (dirtyfile) {
        say("请先保存当前笔记");
        return;
    }
    *note = *doc = 0;
    focus(NOTEPAD);
}

static bool valid(const char *f) {
    return f[0] && f[0] != '.' && !strchr(f, '/') && strlen(f) < 238;
}

void save_notes(void) {
    if (!*doc) {
        int n = 1;
        char p[512];
        do {
            snprintf(filename, sizeof(filename), "Note %02d.txt", n++);
            snprintf(p, sizeof(p), HOME "/%s", filename);
        } while (!access(p, F_OK));
        dialog_mode = 0;
        popup = DIALOG;
        focus(FILENAME);
        return;
    }
    char p[512];
    snprintf(p, sizeof(p), HOME "/%s", doc);
    if (save(p, note, strlen(note))) {
        dirtyfile = 0;
        say("已保存到我的文件");
        if (wins[FILES].exists)
            list(section);
    } else
        say("保存失败");
}

static void finish_name(void) {
    if (!valid(filename)) {
        say("请输入有效的文件名");
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), HOME "/%s", filename);
    if (!strchr(filename, '.') && !dialog_mode) {
        g_strlcat(filename, ".txt", sizeof(filename));
        g_strlcat(path, ".txt", sizeof(path));
    }
    if (!access(path, F_OK)) {
        say("已存在同名文件");
        return;
    }
    if (dialog_mode) {
        if (selected >= 0 && selected < nentry) {
            char p[512];
            snprintf(p, sizeof(p), HOME "/%s", contents[selected].name);
            if (!rename(p, path)) {
                if (!strcmp(doc, contents[selected].name))
                    g_strlcpy(doc, filename, sizeof(doc));
                say("已重命名");
            } else
                say("重命名失败");
            list(0);
        }
        popup = 0;
        focus(0);
    } else {
        g_strlcpy(doc, filename, sizeof(doc));
        popup = 0;
        focus(NOTEPAD);
        save_notes();
    }
}

static void setpopup(int id) {
    popup = popup == id ? 0 : id;
    focus(popup == FINDMENU ? FINDPAGE : 0);
}

static void zoom_by(int delta) {
    zoom = delta ? CLAMP(zoom + delta, 40, 210) : 100;
    send_cmd(SAIL_ZOOM, zoom, NULL);
    dirty = true;
}

void action(int act, int v) {
    dirty = true;
    int old = popup;
    if (act != CONTEXT && act != SETVOL && act != CHANGE_ZOOM && act != WEBFIND && act != NAME &&
        act != NO)
        popup = 0;
    switch (act) {
        case NO:
            break;
        case OPEN:
            open_app(v);
            break;
        case TOP:
            activate(v);
            break;
        case CLOSE:
            close_app(v);
            break;
        case HIDE:
            wins[v].hidden = true;
            show_top();
            focus(front == NOTE ? NOTEPAD : 0);
            break;
        case GROW:
            change_size(v);
            break;
        case DRAG:
            activate(v);
            if (tick() - last_click < 320) {
                change_size(v);
                last_click = 0;
                break;
            }
            last_click = tick();
            if (!wins[v].big) {
                dragging = v;
                dx = mx - wins[v].x;
                dy = my - wins[v].y;
            }
            break;
        case CONTEXT:
            setpopup(v);
            if (!v && front == NOTE)
                focus(NOTEPAD);
            break;
        case GO_HOME:
            list(0);
            activate(FILES);
            break;
        case GO_MEDIA:
            list(1);
            activate(FILES);
            break;
        case ADDRESS:
            focus(URLBOX);
            break;
        case CONTENT:
            focus(BLUR);
            break;
        case COMMAND:
            focus(0);
            *warning = 0;
            if (v == SAIL_MUTE) {
                muted = !muted;
                send_cmd(v, muted, NULL);
            } else if (channels[WEB] < 0)
                browse(location);
            else
                send_cmd(v, 0, NULL);
            break;
        case CHANGE_ZOOM:
            zoom_by(v);
            break;
        case FULLSCREEN:
            fullscreen(!full);
            break;
        case MARK: {
            int i = present_bookmark();
            if (i >= 0) {
                action(UNMARK, i);
                break;
            }
            if (nmarks >= LEN(marks)) {
                say("书签已满");
                break;
            }
            if (!*location)
                break;
            g_strlcpy(marks[nmarks].url, location, sizeof(marks[0].url));
            g_strlcpy(marks[nmarks].label, *title ? title : location, sizeof(marks[0].label));
            char *bad = NULL;
            if (!g_utf8_validate(marks[nmarks].label, -1, (const char **)&bad))
                *bad = 0;
            nmarks++;
            write_marks();
            say("已添加书签");
            break;
        }
        case UNMARK:
            if (v >= 0 && v < nmarks) {
                for (int i = v + 1; i < nmarks; i++)
                    marks[i - 1] = marks[i];
                nmarks--;
                write_marks();
                if (old == BOOKMENU)
                    popup = BOOKMENU;
                say("已移除书签");
            }
            break;
        case GO_MARK:
            if (v >= 0 && v < nmarks)
                browse(marks[v].url);
            break;
        case SIDE:
            list(v);
            break;
        case GO_ITEM:
            if (selected == v)
                showdoc(v);
            else
                selected = v;
            break;
        case OPEN_DOC:
            showdoc(v);
            break;
        case RENAME:
            if (selected >= 0 && selected < nentry && !section) {
                dialog_mode = 1;
                g_strlcpy(filename, contents[selected].name, sizeof(filename));
                popup = DIALOG;
                focus(FILENAME);
            }
            break;
        case REMOVE:
            if (selected < 0 || selected >= nentry || section)
                break;
            if (v < 0) {
                char p[512];
                snprintf(p, sizeof(p), HOME "/%s", contents[selected].name);
                if (!unlink(p)) {
                    if (!strcmp(doc, contents[selected].name))
                        *doc = 0;
                    say("已删除");
                }
                list(0);
            } else
                popup = DANGER;
            break;
        case WRITE_NEW:
        case NEWNOTE:
            newdoc();
            break;
        case SAVE:
            save_notes();
            break;
        case DOCUMENT:
            focus(NOTEPAD);
            break;
        case NAME:
            if (v < 0)
                finish_name();
            else
                focus(FILENAME);
            break;
        case WEBFIND:
            if (v)
                send_cmd(SAIL_FIND, 0, findtext);
            else
                focus(FINDPAGE);
            break;
        case TOGGLE_NIGHT:
            night = !night;
            wallpaper();
            write_settings();
            break;
        case TOGGLE_MUTE:
            setvol(volume ? 0 : lastvol);
            write_settings();
            break;
        case POWER_OFF:
        case REBOOT:
            if (dirtyfile) {
                activate(NOTE);
                save_notes();
                if (dirtyfile)
                    return;
            }
            write_settings();
            if (ioctl(fb, act == POWER_OFF ? JM_POWER : JM_RESTART, 0) < 0)
                say("写入磁盘失败，未执行电源操作");
            break;
        case DESKTOP:
            if (full)
                fullscreen(0);
            for (int i = 1; i < NAPP; i++)
                wins[i].hidden = true;
            show_top();
            focus(0);
            break;
    }
}

static void insert_text(const char *s) {
    int n = strlen(s);
    if (!n || !line.buf)
        return;
    if (line.select) {
        line.buf[0] = 0;
        line.pos = 0;
        line.select = false;
    }
    int len = strlen(line.buf);
    if (n + len > line.limit)
        return;
    memmove(line.buf + line.pos + n, line.buf + line.pos, len - line.pos + 1);
    memcpy(line.buf + line.pos, s, n);
    line.pos += n;
    if (edit == NOTEPAD)
        dirtyfile = 1;
    dirty = true;
}

void commit_text(const char *s) {
    if (edit)
        insert_text(s);
    else if (front == WEB && !popup)
        send_cmd(SAIL_INSERT, 0, s);
}

static void textkey(int k) {
    char *str = line.buf;
    if (!str)
        return;
    dirty = true;
    int len = strlen(str);
    int pos = CLAMP(line.pos, 0, len);
    line.pos = pos;
    if (ctrl) {
        if (k == 30)
            line.select = true;
        else if (k == 46 || k == 45) {
            g_strlcpy(clipboard, str, sizeof(clipboard));
            if (k == 45) {
                str[0] = 0;
                line.pos = 0;
                line.select = false;
                if (edit == NOTEPAD)
                    dirtyfile = 1;
            }
        } else if (k == 47)
            insert_text(clipboard);
        return;
    }
    if (k == 28 || k == 156) {
        if (edit == URLBOX) {
            char addr[2048];
            g_strlcpy(addr, str, sizeof(addr));
            browse(addr);
        } else if (edit == FILENAME)
            finish_name();
        else if (edit == FINDPAGE)
            send_cmd(SAIL_FIND, 0, findtext);
        else if (edit == NOTEPAD)
            insert_text("\n");
        return;
    }
    if (k == 14 || k == 211) {
        if (line.select) {
            *str = 0;
            line.pos = 0;
            line.select = false;
        } else if (k == 14 && pos > 0) {
            int back = g_utf8_find_prev_char(str, str + pos) - str;
            memmove(str + back, str + pos, len - pos + 1);
            line.pos = back;
        } else if (k == 211 && pos < len) {
            char *p = g_utf8_next_char(str + pos);
            memmove(str + pos, p, strlen(p) + 1);
        }
        if (edit == NOTEPAD)
            dirtyfile = 1;
        return;
    }
    if (k == 203 || k == 205 || k == 199 || k == 207) {
        if (k == 199 || (k == 203 && line.select))
            line.pos = 0;
        else if (k == 207 || (k == 205 && line.select))
            line.pos = len;
        else if (k == 203 && pos)
            line.pos = g_utf8_find_prev_char(str, str + pos) - str;
        else if (k == 205 && pos < len)
            line.pos = g_utf8_next_char(str + pos) - str;
        line.select = false;
        return;
    }
    static const char normal[] =
        "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] =
        "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    if (k < LEN(normal) && k >= 2 && normal[k] >= 32) {
        char ch[] = {((!!shift) ^ (caps && isalpha(normal[k]))) ? upper[k] : normal[k], 0};
        insert_text(ch);
    }
}

static int evkey(int k) {
    if (k < 128)
        return k;
    switch (k) {
        case 156:
            return 96;
        case 157:
            return 97;
        case 181:
            return 98;
        case 184:
            return 100;
        case 199:
            return 102;
        case 200:
            return 103;
        case 201:
            return 104;
        case 203:
            return 105;
        case 205:
            return 106;
        case 207:
            return 107;
        case 208:
            return 108;
        case 209:
            return 109;
        case 210:
            return 110;
        case 211:
            return 111;
        default:
            return 0;
    }
}

void keyboard(int k, int down) {
    if (k == 42 || k == 54)
        shift = down;
    if (k == 29 || k == 157)
        ctrl = down;
    if (k == 56 || k == 184)
        alt = down;
    if (k == 58 && down)
        caps = !caps;
    if (down) {
        if (ctrl && k == 57) {
            ime_toggle();
            return;
        }
        if (!alt && !ctrl && ime_key(k, shift))
            return;
        if (k == 1) {
            if (popup) {
                popup = 0;
                focus(front == NOTE ? NOTEPAD : 0);
                return;
            }
            if (edit) {
                focus(0);
                return;
            }
            if (full)
                fullscreen(0);
        }
        if ((popup == DIALOG || popup == DANGER) && k != 1) {
            if (popup == DIALOG)
                textkey(k);
            else if (k == 28)
                action(REMOVE, -1);
            return;
        }
        if (alt && k == 62 && front) {
            action(CLOSE, front);
            return;
        }
        if (alt && k == 15 && nlevels > 0) {
            activate(levels[MAX(0, nlevels - 2)]);
            return;
        }
        if (k == 59) {
            action(OPEN, WEB);
            return;
        }
        if (k == 60) {
            action(OPEN, FILES);
            return;
        }
        if (k == 61) {
            action(OPEN, MOVIE);
            return;
        }
        if (k == 62) {
            action(OPEN, NOTE);
            return;
        }
        if (k == 64 || k == 65) {
            action(OPEN, k == 64 ? METER : PREF);
            return;
        }
        if (k == 68) {
            action(OPEN, BOARD);
            return;
        }
        if (k == 66) {
            browse(BILI);
            return;
        }
        if (k == 67) {
            action(DESKTOP, 0);
            return;
        }
        if (k == 87 && uses_webkit(front)) {
            action(FULLSCREEN, 0);
            return;
        }
        if (front == NOTE && ctrl && k == 31) {
            save_notes();
            return;
        }
        if (front == NOTE && ctrl && k == 49) {
            newdoc();
            return;
        }
        if (front == FILES) {
            if (ctrl && k == 49) {
                newdoc();
                return;
            }
            if (k == 28)
                showdoc(selected);
            if (k == 211)
                action(REMOVE, selected);
            if (ctrl && k == 19)
                action(RENAME, 0);
            if (k == 200 || k == 208) {
                selected = nentry ? CLAMP(selected + (k == 200 ? -1 : 1), 0, nentry - 1) : -1;
                int visible = MAX(1, (wins[FILES].h - HEAD - 111) / 55);
                if (selected < scroll)
                    scroll = MAX(0, selected);
                else if (selected >= scroll + visible)
                    scroll = selected - visible + 1;
                dirty = true;
            }
            return;
        }
        if (k == 63 && uses_webkit(front) && front != WEB) {
            if (channels[front] < 0)
                open_app(front);
            else
                send_to(front, SAIL_REFRESH, 0, NULL);
            return;
        }
        if (front == WEB) {
            if (ctrl && k == 38) {
                if (full)
                    fullscreen(0);
                popup = 0;
                focus(URLBOX);
                return;
            }
            if (ctrl && k == 48) {
                action(CONTEXT, BOOKMENU);
                return;
            }
            if (ctrl && k == 33) {
                action(CONTEXT, FINDMENU);
                return;
            }
            if (ctrl && k == 32) {
                action(MARK, 0);
                return;
            }
            if (ctrl && (k == 12 || k == 13 || k == 11)) {
                zoom_by(k == 11 ? 0 : k == 13 ? 10 : -10);
                return;
            }
            if (alt && (k == 203 || k == 205)) {
                action(COMMAND, k == 203 ? SAIL_BACK : SAIL_FORWARD);
                return;
            }
            if (k == 63 || (ctrl && k == 19)) {
                action(COMMAND, SAIL_REFRESH);
                return;
            }
        }
        if (edit) {
            textkey(k);
            return;
        }
    }
    if (uses_webkit(front) && !popup && !edit && evkey(k))
        compositor_key(evkey(k), down);
}

static void pointer_route(int b, int wheel) {
    Window t = wins[front];
    if (!uses_webkit(front) || !t.exists)
        return;
    int x = mx - t.x, y = my - t.y - client_top(front);
    Spot h = hit(mx, my);
    if (popup || h.act != CONTENT || h.value != front)
        x = -1;
    compositor_pointer(x, y, b, wheel);
}

void mouse_event(struct jm_event e) {
    if (e.type == JM_WHEEL) {
        if (front == FILES) {
            scroll += e.a;
            dirty = true;
        } else
            pointer_route(buttons, e.a);
        return;
    }
    int old = buttons;
    buttons = e.code;
    mx = CLAMP(mx + e.a, 0, W - 1);
    my = CLAMP(my + e.b, 0, H - 1);
    cursor_dirty = 1;
    int first = (buttons & 1) && !(old & 1), released = !(buttons & 1) && (old & 1);
    if (dragging) {
        Window *t = wins + dragging;
        t->x = CLAMP(mx - dx, 0, W - t->w);
        t->y = CLAMP(my - dy, SH, MAX(SH, H - t->h - 99));
        dirty = true;
        if (released)
            dragging = 0;
        return;
    }
    if (slidew) {
        setvol((mx - slidex) * 100 / slidew);
        if (released) {
            slidew = 0;
            write_settings();
        }
        return;
    }
    Spot s = hit(mx, my);
    int hv = s.act == OPEN && my > H - 112 ? s.value : 0;
    if (hv != hover) {
        hover = hv;
        dirty = true;
    }
    if (first) {
        if (s.act == IME_PICK) {
            ime_select(s.value);
            return;
        }
        if (s.act == IME_TOGGLE) {
            ime_toggle();
            return;
        }
        ime_cancel();
        if (popup && s.act != CONTEXT && s.act != GO_MARK && s.act != UNMARK && s.act != POWER_OFF &&
            s.act != REBOOT && s.act != SETVOL && s.act != MARK && s.act != CHANGE_ZOOM &&
            s.act != WEBFIND && s.act != NAME && s.act != REMOVE && s.act != OPEN &&
            s.act != FULLSCREEN && s.act != GO_HOME && s.act != TOGGLE_MUTE) {
            popup = 0;
            focus(0);
            return;
        }
        if (s.act == NO) {
            popup = 0;
            focus(0);
            return;
        }
        for (int i = count_hits - 1; i >= 0; i--) {
            if (hits[i].act != TOP)
                continue;
            int id = hits[i].value;
            Window t = wins[id];
            if (mx < t.x || mx >= t.x + t.w || my < t.y || my >= t.y + t.h)
                continue;
            if (id != front && s.act != OPEN && !popup)
                activate(id);
            break;
        }
        if (s.act == SETVOL) {
            slidex = s.x + 3;
            slidew = s.w - 6;
            setvol((mx - slidex) * 100 / slidew);
            return;
        }
        action(s.act, s.value);
        if (s.act != CONTENT)
            return;
    }
    if (uses_webkit(front))
        pointer_route(buttons, 0);
}

/* Only the changed texture passes through the fast path. No painting into a
 * client's shared memory. The cursor has its own small saved-under region. */
static void present_area(int x, int y, int w, int h) {
    if (x < 0 || y < 0)
        return;
    w = MIN(w, W - x);
    h = MIN(h, H - y);
    if (w <= 0 || h <= 0)
        return;
    if (x == 0 && w == W && status.pitch == W * 4u)
        memcpy(screen + y * status.pitch, pixels + y * W * 4, (size_t)h * W * 4);
    else
        for (int k = y; k < y + h; k++)
            memcpy(screen + status.pitch * k + 4 * x, pixels + 4 * (W * k + x), w * 4);
}

static void cursor(void) {
    if (cx >= 0)
        present_area(cx, cy, 26, 32);
    cx = mx;
    cy = my;
    unsigned *ptr = (void *)cairo_image_surface_get_data(cursor_layer);
    for (int j = 0; j < 32 && j + cy < H; j++)
        for (int i = 0; i < 26 && i + cx < W; i++) {
            unsigned p = ptr[j * 26 + i];
            if ((p >> 24) > 110)
                *(unsigned *)(screen + status.pitch * (cy + j) + 4 * (cx + i)) = p;
        }
    cursor_dirty = false;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    setbuf(stdout, NULL);
    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    keys = open("/dev/events", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fb < 0 || keys < 0 || ioctl(fb, JM_INFO, &status))
        return 1;
    W = status.width;
    H = status.height;
    screen = mmap(NULL, status.pitch * H, PROT_WRITE | PROT_READ, MAP_SHARED, fb, 0);
    if (screen == MAP_FAILED)
        return 2;
    surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    pixels = cairo_image_surface_get_data(surface);
    cursor_layer = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 26, 32);
    cr = cairo_create(cursor_layer);
    pointer(2, 2, 0);
    cairo_destroy(cr);
    cr = cairo_create(surface);
    for (int i = 0; i < NAPP; i++)
        channels[i] = children[i] = -1;
    preferences();
    ime_init();
    render_init();
    show_time();
    mx = W / 2;
    my = H / 2;
    wl_fd = compositor_start(W, H);
    if (wl_fd < 0) {
        perror("Dawn");
        return 3;
    }
    fprintf(stderr, "[Dawn] desktop ready at %lu ms\n", tick());
    uint64_t next = 0;
    bool first = true;
    while (1) {
        compositor_step();
        update_browser();
        struct jm_event ev[48];
        int n = read(keys, ev, sizeof(ev));
        if (n > 0)
            for (int i = 0; i < n / (int)sizeof(*ev); i++) {
                if (ev[i].type == JM_KEY)
                    keyboard(ev[i].code, ev[i].a);
                else
                    mouse_event(ev[i]);
            }
        uint64_t stamp = tick();
        if (stamp >= next) {
            int m = current.tm_min, link = status.link;
            show_time();
            ioctl(fb, JM_INFO, &status);
            if (m != current.tm_min || front == METER || link != status.link)
                dirty = true;
            next = stamp + 800;
        }
        if (*toast && stamp >= until) {
            *toast = 0;
            dirty = true;
        }
        for (int app = 1; app < NAPP; app++) {
            struct texture *canvas = &textures[app];
            if (canvas->seq == shown[app])
                continue;
            Window t = wins[app];
            int top = client_top(app);
            if (front == app && !dirty && !popup && !composing() && !toast[0] && canvas->seq &&
                (app != WEB || !warning[0]) && canvas->w == t.w && canvas->h == t.h - top) {
                struct damage d = canvas->pending;
                int x = t.x + d.x, y = t.y + top + d.y, w = d.r - d.x, h = d.b - d.y;
                if (w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= W && y + h <= H) {
                    cairo_surface_flush(surface);
                    for (int i = 0; i < h; i++) {
                        int left = d.x, right = d.r, dy = t.y + t.h - y - i;
                        if (!t.big && dy <= 17) {
                            const int inset[] = {17, 14, 11, 9, 8, 7, 6, 5, 4,
                                                 4,  3,  3,  2, 2, 2, 1, 1, 1};
                            left = MAX(left, inset[dy]);
                            right = MIN(right, t.w - inset[dy]);
                        }
                        if (right > left)
                            memcpy(pixels + 4 * (W * (y + i) + t.x + left),
                                   canvas->pixels + canvas->w * (d.y + i) + left, (right - left) * 4);
                    }
                    cairo_surface_mark_dirty_rectangle(surface, x, y, w, h);
                    present_area(x, y, w, h);
                    if (cx < x + w && cy < y + h && cx + 26 > x && cy + 32 > y)
                        cursor_dirty = 1;
                } else
                    dirty = true;
            } else if (t.exists && !t.hidden && (!full || front == app))
                dirty = true;
            shown[app] = canvas->seq;
            canvas->pending = (struct damage){0};
        }
        if (dirty) {
            draw_ui();
            cairo_surface_flush(surface);
            present_area(0, 0, W, H);
            cursor_dirty = 1;
            dirty = false;
            if (first) {
                first = false;
                fprintf(stderr, "[Dawn] desktop displayed at %lu ms\n", tick());
            }
        }
        if (cursor_dirty)
            cursor();
        compositor_step();
        struct pollfd events[2 + NAPP] = {{wl_fd, POLLIN, 0}, {keys, POLLIN, 0}};
        int count = 2;
        for (int i = 1; i < NAPP; i++)
            if (channels[i] >= 0)
                events[count++] = (struct pollfd){channels[i], POLLIN, 0};
        poll(events, count, count > 2 ? 12 : 70);
    }
}
