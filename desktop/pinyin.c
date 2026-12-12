/* A small offline, opt-in composer shared by Dawn's text fields and Sail.
 * The dictionary maps complete pinyin keys to ordered UTF-8 candidates.
 * A composition never sees the existing contents of a text field. */
#include <stdio.h>
#include <string.h>
#include "dawn.h"

enum { PAGE_SIZE_IME = 5, MAX_CANDIDATES = 320 };

static char lexicon[65536];
static char pending[31];
static char choices[MAX_CANDIDATES][48];
static int count, page;
bool chinese;

void ime_init(void) {
    FILE *src = fopen("/etc/pinyin.txt", "rb");
    if (!src)
        return;
    size_t n = fread(lexicon, 1, sizeof(lexicon) - 1, src);
    lexicon[n] = 0;
    fclose(src);
}

bool composing(void) {
    return pending[0] != 0;
}

void ime_cancel(void) {
    if (composing())
        dirty = true;
    pending[0] = 0;
    count = page = 0;
}

void ime_toggle(void) {
    ime_cancel();
    if (!lexicon[0]) {
        say("未找到拼音词表");
        return;
    }
    chinese = !chinese;
    say(chinese ? "中文拼音   ·   空格选词，- / + 翻页" : "英文输入   ·   Ctrl + 空格切换");
}

static void lookup(void) {
    size_t n = strlen(pending);
    page = count = 0;
    dirty = true;
    if (!n)
        return;
    const char *p = lexicon;
    while (*p) {
        if (!strncmp(p, pending, n) && p[n] == ' ') {
            p += n + 1;
            while (*p && *p != '\n' && count < MAX_CANDIDATES) {
                size_t len = strcspn(p, " \n");
                if (len && len < sizeof(choices[0])) {
                    memcpy(choices[count], p, len);
                    choices[count++][len] = 0;
                }
                p += len;
                while (*p == ' ')
                    ++p;
            }
            break;
        }
        p = strchr(p, '\n');
        if (!p)
            return;
        ++p;
    }
}

void ime_select(int i) {
    if (i == -2 || i == -3) {
        page = CLAMP(page + (i == -2 ? -1 : 1), 0, MAX(0, (count - 1) / PAGE_SIZE_IME));
        dirty = true;
        return;
    }
    if (i == -1)
        commit_text(pending);
    else if (i >= 0 && i < count)
        commit_text(choices[i]);
    else
        return;
    ime_cancel();
}

bool ime_key(int code, bool shift) {
    if (!chinese || !(edit || (front == WEB && !popup)))
        return false;
    static const char letters[] =
        "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0qwertyuiop\0\0\0\0asdfghjkl\0\0\0\0\0zxcvbnm";
    size_t len = strlen(pending);
    if (code >= 0 && code < (int)sizeof(letters) && letters[code] && !shift) {
        if (len < sizeof(pending) - 1) {
            pending[len] = letters[code];
            pending[len + 1] = 0;
            lookup();
        }
        return true;
    }
    if (!len) {
        /* Full-width sentence marks in plain text, never auto-substitute
         * punctuation while naming files or entering a URL. */
        if (edit == NOTEPAD || (!edit && front == WEB)) {
            const char *mark = NULL;
            if (code == 51)
                mark = shift ? "《" : "，";
            if (code == 52)
                mark = shift ? "》" : "。";
            if (code == 39)
                mark = shift ? "：" : "；";
            if (code == 2 && shift)
                mark = "！";
            if (code == 53 && shift)
                mark = "？";
            if (mark) {
                commit_text(mark);
                return true;
            }
        }
        return false;
    }
    if (code == 1)
        ime_cancel();
    else if (code == 14) {
        pending[len - 1] = 0;
        lookup();
    } else if (code == 12 || code == 201)
        ime_select(-2);
    else if (code == 13 || code == 209)
        ime_select(-3);
    else if (code == 28 || code == 156)
        ime_select(-1);
    else if (code == 57)
        ime_select(count ? page * PAGE_SIZE_IME : -1);
    else if (code >= 2 && code <= 6)
        ime_select(page * PAGE_SIZE_IME + code - 2);
    else
        return false;
    return true;
}

void ime_draw(void) {
    if (!composing())
        return;
    const int w = MIN(584, W - 32), x = (W - w) / 2, y = H - (full ? 109 : 202);
    shadow(x, y, w, 87, 16);
    box(x, y, w, 87, 16, WHITE, 1);
    edge(x, y, w, 87, 16, FAINT, 1);
    add(x, y, w, 87, IME_PICK, -4);
    label(x + 21, y + 22, w - 150, 16, 600, TEAL, pending);
    bar(x + 18, y + 40, x + w - 18, y + 40, 1, FAINT, 1);
    if (count > PAGE_SIZE_IME) {
        char pg[28];
        snprintf(pg, sizeof(pg), "%d / %d", page + 1, (count + PAGE_SIZE_IME - 1) / PAGE_SIZE_IME);
        center(x + w - 68, y + 22, 12, 500, SUB, pg);
        icon(CHEVLEFT, x + w - 111, y + 22, 16, SUB);
        icon(CHEVRIGHT, x + w - 25, y + 22, 16, SUB);
        add(x + w - 129, y + 3, 36, 34, IME_PICK, -2);
        add(x + w - 43, y + 3, 36, 34, IME_PICK, -3);
    }
    if (!count) {
        label(x + 21, y + 62, w - 36, 14, 400, SUB, "继续输入拼音，回车输入原文，Esc 取消");
        return;
    }
    int n = MIN(PAGE_SIZE_IME, count - page * PAGE_SIZE_IME);
    int cell = (w - 24) / n;
    for (int i = 0; i < n; i++) {
        int pos = x + 12 + cell * i, index = page * PAGE_SIZE_IME + i;
        char num[] = {'1' + i, 0};
        if (!i)
            box(pos, y + 46, cell - 3, 33, 9, PALE, 1);
        label(pos + 10, y + 62, 14, 13, 500, SUB, num);
        label(pos + 29, y + 62, cell - 34, 17, 600, i ? INK : TEAL, choices[index]);
        add(pos, y + 43, cell, 42, IME_PICK, index);
    }
}
