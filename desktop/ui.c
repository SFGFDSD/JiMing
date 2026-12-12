#include <stdio.h>
#include <string.h>
#include <math.h>
#include "dawn.h"

Spot hits[400];
int count_hits;

void add(int x, int y, int w, int h, int act, int v) {
    if (count_hits < LEN(hits))
        hits[count_hits++] = (Spot){x, y, w, h, act, v};
}

Spot hit(int x, int y) {
    for (int i = count_hits - 1; i >= 0; i--) {
        Spot r = hits[i];
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return r;
    }
    return (Spot){0};
}

static bool over(int x, int y, int w, int h) {
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static void keycap(int x, int y, char *text) {
    box(x - 17, y - 11, 34, 22, 6, 0xe8eff3, 1);
    center(x, y, 12, 600, SUB, text);
}

static void btn(int x, int y, int w, char *text, int col, int act, int v) {
    bool on = over(x, y, w, 34);
    box(x, y, w, 34, 10, col, on ? .86 : 1);
    center(x + w / 2, y + 17, 14, 600, col == TEAL || col == RED ? WHITE : INK, text);
    add(x, y, w, 34, act, v);
}

static void gbtn(int glyph, int x, int y, int color, int act, int v) {
    if (over(x - 15, y - 15, 30, 30) && !popup)
        box(x - 15, y - 15, 30, 30, 9, 0x90b1ba, .18);
    icon(glyph, x, y, 19, color);
    add(x - 16, y - 16, 32, 32, act, v);
}

static void item(int x, int y, int w, int glyph, const char *text, const char *hint, int act, int v) {
    if (over(x, y, w, 36))
        box(x, y, w, 36, 9, PALE, 1);
    if (glyph >= 0)
        icon(glyph, x + 19, y + 18, 17, TEAL);
    label(x + 37, y + 18, w - 60, 14, 500, INK, text);
    if (hint)
        label(x + w - 52, y + 18, -1, 12, 500, SUB, hint);
    add(x, y, w, 36, act, v);
}

static const char *day[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};

static void ipstr(char *s, uint32_t v) {
    unsigned char *p = (void *)&v;
    sprintf(s, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
}

static void infoline(int x, int y, int w, const char *k, const char *v) {
    label(x, y, 98, 13, 400, SUB, k);
    label(x + 104, y, w - 104, 13, 600, INK, v);
}

static void netinfo(int x, int y, int w) {
    char v[128];
    ipstr(v, status.ip);
    infoline(x, y, w, "IPv4 地址", v);
    ipstr(v, status.gateway);
    infoline(x, y + 28, w, "网关", v);
    ipstr(v, status.dns);
    infoline(x, y + 56, w, "DNS", v);
}

static void volslide(int x, int y, int w) {
    icon(volume ? AUDIO : SILENT, x + 10, y, 20, SUB);
    add(x - 5, y - 16, 35, 32, TOGGLE_MUTE, 0);
    int l = x + 36, n = w - 87;
    box(l, y - 3, n, 6, 3, 0xdde5ea, 1);
    box(l, y - 3, n * volume / 100, 6, 3, TEAL, 1);
    circle(l + n * volume / 100, y, 8, 0x064b59, .18);
    circle(l + n * volume / 100, y - 1, 6.5, TEAL, 1);
    char s[16];
    sprintf(s, "%d%%", volume);
    label(x + w - 42, y, -1, 13, 600, INK, s);
    add(l - 3, y - 16, n + 6, 32, SETVOL, 0);
}

static void field(int x, int y, int w, int h, const char *s, int name) {
    box(x, y, w, h, 10, WHITE, 1);
    edge(x, y, w, h, 10, edit == name ? TEAL : 0xcad7df, 1);
    cairo_save(cr);
    cairo_rectangle(cr, x + 8, y + 3, w - 16, h - 6);
    cairo_clip(cr);
    if (edit == name && line.select)
        box(x + 7, y + 5, w - 14, h - 10, 5, 0xc4e7ff, 1);
    if (edit == name) {
        char t[2500];
        int ahead = MIN((int)sizeof(t) - 1, line.pos);
        memcpy(t, s, ahead);
        t[ahead] = 0;
        int offset = MAX(0, (int)strlen(t) * 8 + 22 - w);
        int dx = label(x + 12 - offset, y + h / 2, -1, 14, 400, INK, s);
        if (!line.select) {
            if (s[ahead])
                dx = label(x + 12 - offset, y + h / 2, -1, 14, 400, INK, t);
            fill(x + 12 + dx - offset, y + 8, 2, h - 16, TEAL, 1);
        }
    } else
        label(x + 12, y + h / 2, w - 24, 14, 400, INK, s);
    cairo_restore(cr);
    add(x, y, w, h, name == URLBOX ? ADDRESS : name == FINDPAGE ? WEBFIND : NAME, 0);
}

static void topbar(void) {
    char s[128];
    fill(0, 0, W, SH, 0x061b31, .35);
    fill(0, SH, W, 1, WHITE, .10);
    emblem(17, 4, 26, 1);
    label(51, 18, -1, 16, 700, WHITE, "霁明");
    add(0, 0, 96, SH, CONTEXT, APPMENU);
    bar(101, 11, 101, 25, 1, WHITE, .32);
    label(119, 18, -1, 14, 600, WHITE, names[front]);
    add(103, 0, 94, SH, OPEN, front);
    if (!front) {
        label(186, 18, -1, 14, 400, WHITE, "文件");
        add(177, 0, 49, SH, OPEN, FILES);
        label(239, 18, -1, 14, 400, WHITE, "书签");
        add(227, 0, 52, SH, CONTEXT, BOOKMENU);
    } else {
        label(211, 18, -1, 14, 400, WHITE, "显示桌面");
        add(194, 0, 100, SH, DESKTOP, 0);
    }
    int rx = W - 195;
    box(rx - 143, 7, 29, 22, 6, WHITE, chinese ? .98 : .18);
    center(rx - 129, 18, 13, 600, chinese ? TEAL : WHITE, chinese ? "中" : "英");
    add(rx - 147, 0, 37, SH, IME_TOGGLE, 0);
    icon(WIRED, rx - 86, 18, 19, WHITE);
    circle(rx - 77, 22, 3, status.link ? 0x5cf2ba : 0xffbf60, 1);
    add(rx - 104, 0, 37, SH, CONTEXT, NETMENU);
    icon(volume ? AUDIO : SILENT, rx - 45, 18, 20, WHITE);
    add(rx - 63, 0, 35, SH, CONTEXT, AUDIOMENU);
    icon(night ? MOON : SUN, rx - 7, 18, 18, WHITE);
    add(rx - 24, 0, 34, SH, TOGGLE_NIGHT, 0);
    bar(rx + 15, 11, rx + 15, 25, 1, WHITE, .35);
    snprintf(s, sizeof(s), "%d 月 %d 日   %02d:%02d", current.tm_mon + 1, current.tm_mday,
             current.tm_hour, current.tm_min);
    label(rx + 29, 18, -1, 14, 600, WHITE, s);
    add(rx + 20, 0, 128, SH, CONTEXT, CLOCKMENU);
    icon(POWER, W - 25, 18, 17, WHITE);
    add(W - 46, 0, 46, SH, CONTEXT, POWERMENU);
}

static void dock(void) {
    const int order[] = {WEB, FILES, MOVIE, NOTE, BOARD, METER, PREF};
    int pitch = 69, n = LEN(order), w = n * pitch + 22, h = 78, y = H - 94, x = (W - w) / 2;
    shadow(x, y, w, h, 25);
    glass(x, y, w, h, 25, 0x25435c, .50);
    bar(x + 27, y + 1, x + w - 27, y + 1, 1, WHITE, .17);
    for (int i = 0; i < n; i++) {
        int id = order[i], cx = x + 11 + pitch * i + pitch / 2;
        int on = hover == id && !popup;
        if (id == METER)
            bar(cx - pitch / 2, y + 16, cx - pitch / 2, y + h - 16, 1, WHITE, .28);
        tile(id, cx - (on ? 30 : 26), y + (on ? -5 : 10), on ? 60 : 52);
        if (wins[id].exists)
            circle(cx, y + h - 8, 2.3, WHITE, 1);
        if (on) {
            int nw = 100;
            box(cx - nw / 2, y - 48, nw, 32, 11, 0x10283a, .92);
            center(cx, y - 32, 13, 600, WHITE, names[id]);
        }
        add(cx - pitch / 2, y - 8, pitch, h + 12, OPEN, id);
    }
}

static void welcome(void) {
    char s[96];
    int x = MAX(54, W / 16), y = MAX(96, H / 6);
    snprintf(s, sizeof(s), "%02d:%02d", current.tm_hour, current.tm_min);
    label(x - 5, y + 2, -1, 80, 500, 0x49738a, s);
    label(x - 5, y, -1, 80, 500, WHITE, s);
    snprintf(s, sizeof(s), "%d 月 %d 日    %s", current.tm_mon + 1, current.tm_mday,
             day[current.tm_wday]);
    label(x + 1, y + 60, -1, 18, 600, WHITE, s);
    add(x, y - 46, 250, 134, CONTEXT, CLOCKMENU);
    /* Start with a clean desktop. Every dock icon opens a real application. */
}

static void traffic(int app, Window t) {
    int x = t.x, y = t.y;
    add(x, y, t.w, app == WEB ? BHEAD : HEAD, DRAG, app);
    int col[] = {0xec7669, 0xf4bc51, 0x43bf99};
    int op[] = {CLOSE, HIDE, GROW};
    int glyph[] = {CROSS, MINUS, ZOOM};
    for (int i = 0; i < 3; i++) {
        int xx = x + 23 + 22 * i;
        circle(xx, y + 22, 6.6, col[i], 1);
        if (over(x + 10, y + 5, 70, 36))
            icon(glyph[i], xx, y + 22, 9, 0x613d36);
        add(xx - 10, y + 9, 20, 26, op[i], app);
    }
}

static void webui(Window t) {
    int x = t.x, y = t.y, w = t.w, h = t.h;
    if (!full) {
        box(x + 1, y + 1, w - 2, BHEAD + 12, 17, 0xf0f5f8, 1);
        fill(x + 1, y + 40, w - 2, 48, PAPER, 1);
        traffic(WEB, t);
        tile(WEB, x + 99, y + 10, 23);
        label(x + 132, y + 21, w - 300, 13, 600, INK, *title ? title : "云帆浏览器");
        if (has_audio)
            icon(muted ? SILENT : AUDIO, x + w - 145, y + 21, 17, TEAL);
        char z[20];
        sprintf(z, "%d%%", zoom);
        label(x + w - 118, y + 21, 52, 13, 500, SUB, z);
        add(x + w - 125, y + 5, 52, 32, CONTEXT, ZOOMMENU);
        gbtn(EXPAND, x + w - 52, y + 21, SUB, FULLSCREEN, 0);
        gbtn(DOTS, x + w - 22, y + 21, SUB, CONTEXT, ZOOMMENU);
        gbtn(CHEVLEFT, x + 23, y + 64, nav & 1 ? INK : 0xa0b0bf, COMMAND, SAIL_BACK);
        gbtn(CHEVRIGHT, x + 55, y + 64, nav & 2 ? INK : 0xa0b0bf, COMMAND, SAIL_FORWARD);
        gbtn(progress < 100 ? CROSS : RELOAD, x + 88, y + 64, INK, COMMAND,
             progress < 100 ? SAIL_STOP : SAIL_REFRESH);
        gbtn(HOUSE, x + 121, y + 64, INK, COMMAND, SAIL_HOME);
        int l = x + 144, r = x + w - 114;
        if (edit == URLBOX)
            field(l, y + 47, r - l, 34, address, URLBOX);
        else {
            box(l, y + 47, r - l, 34, 11, 0xe8eff4, 1);
            bool secure = verified_tls && !*warning && !strncmp(address, "https://", 8);
            bool local = !strncmp(address, "file:", 5);
            icon(local ? DESK : secure ? LOCK : GLOBE, l + 19, y + 64, 16, secure ? TEAL : SUB);
            label(l + 36, y + 64, r - l - 50, 14, 400, INK,
                  !strcmp(address, START_PAGE) ? "起始页" : address);
            add(l, y + 45, r - l, 38, ADDRESS, 0);
        }
        gbtn(HEART, x + w - 92, y + 64, present_bookmark() >= 0 ? RED : SUB, MARK, 0);
        gbtn(BOOKMARKS, x + w - 58, y + 64, SUB, CONTEXT, BOOKMENU);
        gbtn(muted ? SILENT : AUDIO, x + w - 24, y + 64, muted ? RED : SUB, COMMAND, SAIL_MUTE);
        fill(x, y + BHEAD - 1, w, 1, 0xcedbe3, 1);
        if (progress < 100)
            fill(x, y + BHEAD - 2, MAX(10, (w * progress) / 100), 2, TEAL, 1);
        h -= BHEAD;
        y += BHEAD;
    }
    add(x, y, w, h, CONTENT, WEB);
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    draw_client(WEB);
    if (warning[0]) {
        box(x + 18, y + h - 54, w - 36, 40, 10, 0x432b31, .94);
        icon(INFO, x + 40, y + h - 34, 18, 0xffbc8a);
        label(x + 58, y + h - 34, w - 120, 14, 400, WHITE, warning);
        add(x + 18, y + h - 54, w - 36, 40, COMMAND, SAIL_REFRESH);
    }
    cairo_restore(cr);
}

void draw_client(int id) {
    Window t = wins[id];
    int x = t.x, y = t.y + client_top(id), w = t.w, h = t.h - client_top(id);
    struct texture *canvas = &textures[id];
    int port = channels[id];
    if (canvas->pixels && canvas->seq && port >= 0) {
        cairo_surface_t *s = cairo_image_surface_create_for_data(
            (unsigned char *)canvas->pixels, CAIRO_FORMAT_RGB24, canvas->w, canvas->h, canvas->stride);
        cairo_save(cr);
        cairo_translate(cr, x, y);
        if (w != canvas->w || h != canvas->h)
            cairo_scale(cr, w / (double)canvas->w, h / (double)canvas->h);
        cairo_set_source_surface(cr, s, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_surface_destroy(s);
    } else {
        fill(x, y, w, h, 0xf8fbfd, 1);
        tile(id, x + w / 2 - 32, y + h / 2 - 75, 64);
        char text[96];
        snprintf(text, sizeof(text), port >= 0 ? "正在启动%s" : "%s已退出", names[id]);
        center(x + w / 2, y + h / 2 + 23, 18, 600, INK, text);
        center(x + w / 2, y + h / 2 + 54, 13, 400, SUB,
               port >= 0 ? "WebKitGTK   /   2.54.3" : "按 F5 重新打开");
    }
}

static void files_ui(Window t) {
    int x = t.x, y = t.y + HEAD, w = t.w, h = t.h - HEAD;
    fill(x, y, 160, h, 0xebf2f6, 1);
    label(x + 21, y + 27, -1, 12, 600, SUB, "位置");
    for (int i = 0; i < 3; i++) {
        int b = y + 48 + i * 44;
        if (section == i)
            box(x + 12, b, 136, 37, 11, WHITE, 1);
        icon(i == 0 ? FOLDER : i == 1 ? PLAYER : GLOBE, x + 31, b + 18, 19, section == i ? TEAL : SUB);
        label(x + 50, b + 19, 100, 14, 600, section == i ? TEAL : SUB, folders[i]);
        add(x + 12, b, 136, 37, SIDE, i);
    }
    bar(x + 20, y + h - 86, x + 140, y + h - 86, 1, 0xd6e1e7, 1);
    label(x + 20, y + h - 62, 120, 13, 600, SUB, "个人空间");
    char s[100];
    snprintf(s, 100, "%.1f MB 可用", status.free_bytes / 1048576.);
    label(x + 20, y + h - 24, 130, 12, 400, SUB, s);
    box(x + 20, y + h - 44, 119, 5, 3, 0xcddce6, 1);
    box(x + 20, y + h - 44,
        MAX(4, 119.0 * status.disk_bytes / (status.disk_bytes + status.free_bytes + 1)), 5, 3, TEAL, 1);
    x += 160;
    w -= 160;
    fill(x, y, w, h, WHITE, 1);
    label(x + 24, y + 29, w - 180, 18, 600, INK, folders[section]);
    if (!section)
        btn(x + w - 119, y + 13, 99, "＋  新建文本", PALE, WRITE_NEW, 0);
    fill(x + 20, y + 55, w - 40, 1, FAINT, 1);
    int rows = (h - 111) / 55;
    scroll = CLAMP(scroll, 0, MAX(0, nentry - rows));
    if (!nentry) {
        icon(FOLDER, x + w / 2, y + h / 2 - 30, 42, 0xa9c7ce);
        center(x + w / 2, y + h / 2 + 14, 15, 500, SUB, "文件夹为空");
        center(x + w / 2, y + h / 2 + 41, 13, 400, SUB, "在这里保存笔记和下载的文件");
    }
    for (int i = scroll; i < nentry && i < scroll + rows; i++) {
        int a = y + 64 + (i - scroll) * 55;
        Entry r = contents[i];
        if (selected == i || over(x + 12, a, w - 24, 53))
            box(x + 12, a, w - 24, 52, 10, selected == i ? PALE : PAPER, 1);
        tile(r.kind, x + 23, a + 8, 34);
        label(x + 74, a + 18, w - 142, 14, 600, INK, r.name);
        if (section == 2)
            snprintf(s, 100, "%.95s", marks[i].url);
        else if (r.size > 1024 * 1024)
            snprintf(s, 100, "%.2f MB", r.size / 1048576.);
        else
            snprintf(s, 100, "%ld 字节", r.size);
        label(x + 74, a + 37, w - 164, 12, 400, SUB, s);
        icon(CHEVRIGHT, x + w - 34, a + 25, 15, SUB);
        add(x + 12, a, w - 24, 53, GO_ITEM, i);
    }
    if (nentry > rows)
        box(x + w - 7, y + 65 + (h - 120) * scroll / nentry, 4, (h - 120) * rows / nentry, 2, 0xa2b3bf,
            1);
    fill(x + 20, y + h - 50, w - 40, 1, FAINT, 1);
    snprintf(s, 100, "%d 项", nentry);
    label(x + 24, y + h - 25, 90, 13, 400, SUB, s);
    if (selected >= 0 && selected < nentry) {
        if (!section) {
            gbtn(PENCIL, x + w - 175, y + h - 25, SUB, RENAME, 0);
            gbtn(TRASH, x + w - 137, y + h - 25, RED, REMOVE, selected);
        }
        btn(x + w - 113, y + h - 41, 93, "打开", TEAL, OPEN_DOC, selected);
    }
}

static void notepad(Window t) {
    int x = t.x, y = t.y + HEAD, w = t.w, h = t.h - HEAD;
    fill(x, y, w, h, WHITE, 1);
    label(x + 24, y + 26, w - 240, 16, 600, INK, *doc ? doc : "新笔记");
    if (dirtyfile)
        circle(x + w - 207, y + 26, 4, 0xf4ae44, 1);
    btn(x + w - 183, y + 10, 66, "新建", FAINT, NEWNOTE, 0);
    btn(x + w - 107, y + 10, 86, "保存", TEAL, SAVE, 0);
    fill(x + 22, y + 52, w - 44, 1, FAINT, 1);
    if (!*note)
        label(x + 26, y + 82, w - 50, 16, 400, 0x91a8b8, "从这里开始写…");
    paragraph(x + 25, y + 70, w - 50, h - 118, 17, INK, note, edit == NOTEPAD ? line.pos : -1);
    add(x + 15, y + 55, w - 30, h - 95, DOCUMENT, 0);
    char s[96];
    snprintf(s, 96, "%zu 字节     ·     UTF-8", strlen(note));
    label(x + 24, y + h - 22, 200, 12, 400, SUB, s);
    label(x + w - 164, y + h - 22, -1, 12, 500, SUB, "Ctrl + S   保存到磁盘");
}

static void metric(int x, int y, int w, char *name, char *value, double ratio, int accent) {
    box(x, y, w, 91, 13, WHITE, 1);
    label(x + 17, y + 21, w - 30, 13, 500, SUB, name);
    label(x + 17, y + 49, w - 30, 20, 600, INK, value);
    box(x + 17, y + 70, w - 34, 5, 3, FAINT, 1);
    box(x + 17, y + 70, MAX(4, (w - 34) * ratio), 5, 3, accent, 1);
}

static void meter(Window t) {
    int x = t.x + 22, y = t.y + HEAD + 20, w = t.w - 44;
    char s[120];
    int c = (w - 14) / 2;
    snprintf(s, 120, "%u / %u MiB", status.used_mib, status.ram_mib);
    metric(x, y, c, "物理内存", s, status.used_mib / (float)status.ram_mib, 0x218edc);
    snprintf(s, 120, "%.2f / %.0f MiB", status.disk_bytes / 1048576.,
             (status.disk_bytes + status.free_bytes) / 1048576.);
    metric(x + c + 14, y, c, "个人文件", s,
           (double)status.disk_bytes / (status.disk_bytes + status.free_bytes + 1), TEAL);
    y += 108;
    box(x, y, w, 130, 15, WHITE, 1);
    label(x + 17, y + 23, 220, 14, 600, INK, "系统资源");
    snprintf(s, 120, "%u 线程", status.tasks);
    infoline(x + 17, y + 53, w - 34, "任务", s);
    int sec = status.uptime_ms / 1000;
    snprintf(s, 120, "%02d : %02d : %02d", sec / 3600, sec / 60 % 60, sec % 60);
    infoline(x + 17, y + 81, w - 34, "开机时长", s);
    snprintf(s, 120, "%lu 帧  ·  48 kHz  /  双声道", (unsigned long)status.samples);
    infoline(x + 17, y + 107, w - 34, "PCM 输出", s);
    y += 145;
    box(x, y, w, 137, 15, WHITE, 1);
    icon(WIRED, x + 27, y + 24, 20, TEAL);
    label(x + 48, y + 24, w - 60, 14, 600, INK,
          status.link ? "Intel 82540EM    ·    已连接" : "等待网络配置");
    netinfo(x + 17, y + 55, w - 34);
    snprintf(s, 120, "RX  %u     TX  %u", status.rx, status.tx);
    label(x + w - 205, y + 24, 190, 12, 500, SUB, s);
}

static void prefs(Window t) {
    int x = t.x + 22, y = t.y + HEAD + 18, w = t.w - 44;
    box(x, y, w, 100, 16, WHITE, 1);
    tile(SKY, x + 18, y + 18, 64);
    label(x + 102, y + 36, w - 112, 20, 700, INK, "霁明   JiMing");
    char s[100];
    snprintf(s, 100, "First Light   ·   x86-64   ·   %d × %d", W, H);
    label(x + 102, y + 66, w - 112, 14, 400, SUB, s);
    y += 114;
    box(x, y, w, 146, 15, WHITE, 1);
    icon(night ? MOON : SUN, x + 29, y + 29, 23, TEAL);
    label(x + 52, y + 29, 130, 15, 600, INK, "夜色壁纸");
    box(x + w - 66, y + 18, 46, 24, 12, night ? TEAL : 0xc5d0db, 1);
    circle(x + w - (night ? 32 : 54), y + 30, 9, WHITE, 1);
    add(x, y, w, 61, TOGGLE_NIGHT, 0);
    fill(x + 20, y + 62, w - 40, 1, FAINT, 1);
    label(x + 22, y + 87, w - 45, 14, 600, INK,
          status.audio ? "AC97   ·   扬声器" : "未发现 AC97 声卡");
    volslide(x + 20, y + 119, w - 40);
    y += 160;
    box(x, y, w, 88, 15, WHITE, 1);
    item(x + 8, y + 7, w - 16, WIRED, "网络与系统资源", "F6", OPEN, METER);
    item(x + 8, y + 44, w - 16, KEY, "键盘快捷键", NULL, CONTEXT, APPMENU);
    y += 102;
    btn(x + w - 206, y, 90, "重新启动", FAINT, CONTEXT, POWERMENU);
    btn(x + w - 106, y, 106, "关机…", RED, CONTEXT, POWERMENU);
}

static void window(int id) {
    Window t = wins[id];
    int x = t.x, y = t.y, w = t.w, h = t.h;
    if (!t.exists || t.hidden)
        return;
    if (!t.big && !full)
        shadow(x, y, w, h, 17);
    cairo_save(cr);
    roundpath(x, y, w, h, t.big || full ? 0 : 17);
    cairo_clip(cr);
    fill(x, y, w, h, PAPER, 1);
    add(x, y, w, h, TOP, id);
    if (id == WEB)
        webui(t);
    else if (uses_webkit(id)) {
        if (!full) {
            traffic(id, t);
            tile(id, x + 96, y + 13, 25);
            const char *caption = id == MOVIE && client_names[id][0] && strlen(client_names[id]) <= 80
                                      ? client_names[id]
                                      : names[id];
            center(x + w / 2, y + 26, 15, 600, INK, caption);
            gbtn(EXPAND, x + w - 28, y + 26, SUB, FULLSCREEN, 0);
            fill(x, y + HEAD - 1, w, 1, FAINT, 1);
        }
        int top = client_top(id);
        add(x, y + top, w, h - top, CONTENT, id);
        cairo_save(cr);
        cairo_rectangle(cr, x, y + top, w, h - top);
        cairo_clip(cr);
        draw_client(id);
        cairo_restore(cr);
    } else {
        traffic(id, t);
        center(x + w / 2, y + 26, 15, 600, INK, names[id]);
        fill(x, y + HEAD - 1, w, 1, FAINT, 1);
        switch (id) {
            case FILES:
                files_ui(t);
                break;
            case NOTE:
                notepad(t);
                break;
            case PREF:
                prefs(t);
                break;
            case METER:
                meter(t);
                break;
        }
    }
    cairo_restore(cr);
    if (!full && !t.big)
        edge(x, y, w, h, 17, WHITE, .63);
}

static void panel(int x, int y, int w, int h) {
    shadow(x, y, w, h, 16);
    box(x, y, w, h, 16, 0xf9fbfc, .99);
    edge(x, y, w, h, 16, WHITE, .85);
    add(x, y, w, h, NO, 0);
}

static void menu(void) {
    Window t = wins[WEB];
    int x, y, w;
    char s[110];
    switch (popup) {
        case APPMENU:
            panel(12, 42, 260, 383);
            emblem(32, 55, 28, 0);
            label(69, 70, -1, 17, 600, INK, "霁明桌面");
            for (int i = 1; i < NAPP; i++) {
                y = 97 + 39 * (i - 1);
                if (over(21, y, 240, 38))
                    box(21, y, 240, 38, 9, PALE, 1);
                tile(i, 31, y + 5, 27);
                label(70, y + 19, 160, 14, 500, INK, names[i]);
                snprintf(s, 110, "F%d", i == BOARD ? 10 : i <= 4 ? i : i + 1);
                keycap(236, y + 19, s);
                add(21, y, 240, 38, OPEN, i);
            }
            fill(30, 376, 220, 1, FAINT, 1);
            item(22, 381, 238, POWER, "电源选项", NULL, CONTEXT, POWERMENU);
            break;
        case NETMENU:
            x = W - 343;
            panel(x, 42, 320, 197);
            label(x + 23, 70, -1, 16, 600, INK, status.link ? "以太网已连接" : "正在获取网络地址");
            circle(x + 290, 70, 5, status.link ? 0x19b688 : GOLD, 1);
            netinfo(x + 23, 106, 277);
            item(x + 10, 189, 300, WIRED, "系统资源", NULL, OPEN, METER);
            break;
        case AUDIOMENU:
            x = W - 339;
            panel(x, 42, 320, 98);
            label(x + 22, 70, -1, 15, 600, INK, status.audio ? "扬声器   /   AC97" : "未连接");
            volslide(x + 21, 106, 278);
            break;
        case CLOCKMENU:
            x = W - 295;
            panel(x, 42, 281, 126);
            snprintf(s, 110, "%02d:%02d", current.tm_hour, current.tm_min);
            label(x + 24, 86, -1, 37, 600, INK, s);
            snprintf(s, 110, "%d 年 %d 月 %d 日    %s", 1900 + current.tm_year, current.tm_mon + 1,
                     current.tm_mday, day[current.tm_wday]);
            label(x + 24, 137, -1, 15, 500, SUB, s);
            icon(CLOCK, x + 235, 84, 29, TEAL);
            break;
        case BOOKMENU:
            x = front == WEB ? MIN(W - 332, t.x + t.w - 326) : 170;
            y = front == WEB ? t.y + BHEAD + 2 : 43;
            panel(x, y, 315, nmarks * 37 + 63);
            label(x + 21, y + 27, 190, 15, 600, INK, "我的书签");
            if (front == WEB)
                gbtn(PLUS, x + 283, y + 27, TEAL, MARK, 0);
            for (int i = 0; i < nmarks; i++) {
                item(x + 9, y + 49 + 37 * i, 260, GLOBE, marks[i].label, NULL, GO_MARK, i);
                gbtn(CROSS, x + 287, y + 67 + i * 37, SUB, UNMARK, i);
            }
            break;
        case ZOOMMENU:
            x = t.x + t.w - 260;
            y = t.y + 42;
            panel(x, y, 252, 214);
            label(x + 20, y + 28, 80, 14, 600, INK, "缩放");
            gbtn(MINUS, x + 117, y + 28, SUB, CHANGE_ZOOM, -10);
            snprintf(s, 110, "%d%%", zoom);
            center(x + 163, y + 28, 14, 600, TEAL, s);
            add(x + 137, y + 9, 51, 38, CHANGE_ZOOM, 0);
            gbtn(PLUS, x + 211, y + 28, SUB, CHANGE_ZOOM, 10);
            item(x + 8, y + 53, 236, SEARCH, "页内查找", "Ctrl F", CONTEXT, FINDMENU);
            item(x + 8, y + 91, 236, BOOKMARKS, "我的书签", "Ctrl B", CONTEXT, BOOKMENU);
            item(x + 8, y + 129, 236, EXPAND, "全屏浏览", "F11", FULLSCREEN, 0);
            item(x + 8, y + 167, 236, FOLDER, "查看下载", NULL, GO_HOME, 0);
            break;
        case FINDMENU:
            x = t.x + t.w - 355;
            y = t.y + BHEAD - 1;
            panel(x, y, 344, 58);
            field(x + 10, y + 11, 251, 36, findtext, FINDPAGE);
            btn(x + 269, y + 12, 65, "查找", TEAL, WEBFIND, 1);
            break;
        case POWERMENU:
            x = W - 230;
            panel(x, 42, 214, 98);
            item(x + 8, 53, 198, RELOAD, "重新启动", NULL, REBOOT, 0);
            item(x + 8, 93, 198, POWER, "保存并关机", NULL, POWER_OFF, 0);
            break;
        case DIALOG:
        case DANGER:
            fill(0, 0, W, H, 0x051934, .28);
            x = W / 2 - 204;
            y = H / 2 - 95;
            w = 408;
            panel(x, y, w, 190);
            label(x + 23, y + 33, 360, 18, 600, INK,
                  popup == DANGER ? "删除文件？"
                  : dialog_mode   ? "重命名"
                                  : "保存笔记");
            if (popup == DANGER)
                label(x + 23, y + 86, 360, 16, 400, SUB, contents[selected].name);
            else
                field(x + 23, y + 65, w - 46, 42, filename, FILENAME);
            btn(x + w - 208, y + 135, 82, "取消", FAINT, CONTEXT, 0);
            btn(x + w - 115, y + 135, 92, popup == DANGER ? "删除" : "确认",
                popup == DANGER ? RED : TEAL, popup == DANGER ? REMOVE : NAME, -1);
            break;
    }
}

void draw_ui(void) {
    count_hits = 0;
    cairo_set_source_surface(cr, back, 0, 0);
    cairo_paint(cr);
    if (!full) {
        topbar();
        if (!front)
            welcome();
    }
    for (int i = 0; i < nlevels; i++)
        if (!full || levels[i] == front)
            window(levels[i]);
    if (!full && (!front || !wins[front].big))
        dock();
    if (popup)
        menu();
    ime_draw();
    if (*toast && !composing()) {
        int x = W / 2 - 173, y = H - 156;
        box(x, y, 346, 42, 14, 0x0c2034, .94);
        center(W / 2, y + 21, 14, 600, WHITE, toast);
    }
}
