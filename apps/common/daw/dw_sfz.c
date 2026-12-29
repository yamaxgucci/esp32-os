/*
 * QUILT's engine - .SFZ, the part of it that says which recording lies under
 * which keys: <global>, <group> and <region>, default_path, and the words
 * below.  Others are stepped over.  A #include is not followed.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include <string.h>

static int same(const char *a, const char *b) { return !strcmp(a, b); }
static float real(const char *p)
{
    float v = 0, k = 1;
    int   neg = 0;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    for (; *p >= '0' && *p <= '9'; p++) v = v * 10 + (float)(*p - '0');
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++) { k *= .1f; v += (float)(*p - '0') * k; }
    return neg ? -v : v;
}
static int whole(const char *p) { int v = 0, neg = *p == '-'; if (*p == '-' || *p == '+') p++; for (; *p >= '0' && *p <= '9'; p++) v = v * 10 + *p - '0'; return neg ? -v : v; }
static int key(const char *p) /* 60, c4, f#3, eb-1 */
{
    static const int8_t at[7] = { 9, 11, 0, 2, 4, 5, 7 };
    int c = *p | 32;
    if (c < 'a' || c > 'g') return whole(p);
    int k = at[c - 'a'];
    p++;
    if (*p == '#') { k++; p++; } else if (*p == 'b') { k--; p++; }
    return (whole(p) + 1) * 12 + k;
}
static void word(dw_sfz *z, char *dir, size_t dirn, const char *w, const char *v)
{
    if (same(w, "sample")) {
        size_t n = strlen(dir), i = 0;
        if (n >= sizeof z->sample) n = sizeof z->sample - 1;
        memcpy(z->sample, dir, n);
        for (; v[i] && n + 1 < sizeof z->sample; i++) z->sample[n++] = v[i] == '/' ? '\\' : v[i];
        z->sample[n] = 0;
    } else if (same(w, "default_path")) { size_t i = 0; for (; v[i] && i + 1 < dirn; i++) dir[i] = v[i] == '/' ? '\\' : v[i]; dir[i] = 0; }
    else if (same(w, "lokey")) z->lo = key(v); else if (same(w, "hikey")) z->hi = key(v);
    else if (same(w, "key")) z->lo = z->hi = z->root = key(v);
    else if (same(w, "pitch_keycenter")) z->root = key(v);
    else if (same(w, "lovel")) z->vlo = whole(v); else if (same(w, "hivel")) z->vhi = whole(v);
    else if (same(w, "tune") || same(w, "pitch")) z->tune = whole(v); else if (same(w, "transpose")) z->transpose = whole(v);
    else if (same(w, "volume")) z->volume = real(v); else if (same(w, "pan")) z->pan = real(v);
    else if (same(w, "ampeg_release")) z->release = real(v);
    else if (same(w, "group")) z->group = whole(v); else if (same(w, "off_by") || same(w, "offby")) z->off_by = whole(v);
    else if (same(w, "loop_start") || same(w, "loopstart")) z->l0 = whole(v); else if (same(w, "loop_end") || same(w, "loopend")) z->l1 = whole(v);
    else if (same(w, "loop_mode") || same(w, "loopmode")) { z->loop = same(v, "loop_continuous") || same(v, "loop_sustain"); z->once = same(v, "one_shot"); }
    else if (same(w, "offset")) z->offset = whole(v); else if (same(w, "end")) z->end = whole(v);
}

/* A value runs to the line's end or to the next `word=`: names have spaces. */
typedef struct { const dw_src *f; char b[256]; int n, i; uint32_t at; } eye;
static int next(eye *e) { if (e->i == e->n) { e->n = e->f->read(e->f->arg, e->at, e->b, sizeof e->b); e->i = 0; if (e->n <= 0) { e->n = 0; return -1; } e->at += (uint32_t)e->n; } return (uint8_t)e->b[e->i++]; }
static int line_of(eye *e, char *b, int n)
{
    int k = 0, c;
    while ((c = next(e)) >= 0 && c != '\n') if (c != '\r' && k + 1 < n) b[k++] = (char)(c == '\t' ? ' ' : c);
    b[k] = 0;
    return c >= 0 || k;
}
int dw_sfz_read(const dw_src *f, void (*one)(void *, const dw_sfz *), void *arg)
{
    static const dw_sfz plain = { .hi = 127, .vhi = 127, .root = 60, .l0 = -1, .l1 = -1, .end = -1 };
    static char b[512];
    eye    e = { .f = f };
    dw_sfz glob = plain, group = plain, z = plain, *to = &glob;
    char   dir[DW_PATH] = "";
    int    n = 0, open = 0;
    while (line_of(&e, b, sizeof b)) {
        char *p = b, *c = strstr(b, "//");
        if (c) *c = 0;
        for (;;) {
            while (*p == ' ') p++;
            if (!*p) break;
            if (*p == '<') {
                char *q = strchr(p, '>');
                if (!q) break;
                *q = 0;
                if (open) { one(arg, &z); n++; open = 0; }
                if (same(p + 1, "region")) { z = group; to = &z; open = 1; }
                else if (same(p + 1, "group")) { group = glob; to = &group; }
                else if (same(p + 1, "global")) { glob = plain; group = plain; to = &glob; }
                else if (same(p + 1, "control")) to = &glob;
                else { static dw_sfz none; to = &none; } /* <curve>, <effect> */
                if (to == &glob) group = glob;
                p = q + 1;
                continue;
            }
            char *eq = strchr(p, '=');
            if (!eq) break;
            *eq = 0;
            char *v = eq + 1, *end = v + strlen(v), *two = strchr(v, '='), *tag = strchr(v, '<');
            if (tag && (!two || tag < two)) end = tag;
            else if (two) { while (two > v && two[-1] != ' ') two--; end = two; }
            const char was = *end;
            char *stop = end;
            while (stop > v && stop[-1] == ' ') stop--;
            const char was2 = *stop;
            *stop = 0;
            word(to, dir, sizeof dir, p, v);
            if (to == &glob) group = glob;
            *stop = was2; *end = was;
            p = end;
        }
    }
    if (open) { one(arg, &z); n++; }
    return n;
}
