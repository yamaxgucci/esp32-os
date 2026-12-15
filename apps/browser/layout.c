/*
 * ArgonOS browser - layout.  See layout.h.
 *
 * Blocks stack, text flows and wraps; flex rows and grids become rows of
 * items each as wide as its content (so a menu is a line of links and two
 * real columns stay side by side only when the glass has room); tables get
 * columns when each can have about 110 px, else their cells stack.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "layout.h"
#include "br.h"

#include <stdlib.h>
#include <string.h>

#define GAP 8
#define MIN_COL 110

typedef struct {
    page_t *pg;
    arena_t *a;
    int dry;            /* measuring: emit nothing */
    int max_right;      /* right edge of the widest line, while measuring */
    int depth;
} lctx_t;

typedef struct {
    lctx_t *L;
    int x0, width;
    int32_t y;          /* top of the current line */
    int cur_x;          /* pen, from x0 */
    int asc, desc;      /* of the current line */
    int min_line;
    frag_t *line_first; /* first frag emitted on this line */
    frag_t *before;     /* the frag before the line began */
    int align;
    int space;          /* a space is pending before the next word */
    int start;          /* nothing on this line yet */
    node_t *link;
    int lines;
} inl_t;

static int32_t layout_block(lctx_t *L, node_t *n, int x, int32_t y, int w);
static int32_t layout_flow(lctx_t *L, node_t *parent, int x, int32_t y, int w);

/* ---- frags --------------------------------------------------------------- */

static frag_t *emit(lctx_t *L, int kind)
{
    if (L->dry) return NULL;
    frag_t *f = (frag_t *)arena_alloc(L->a, sizeof(frag_t));
    if (!f) return NULL;
    memset(f, 0, sizeof *f);
    f->kind = (uint8_t)kind;
    if (L->pg->last) L->pg->last->next = f;
    else L->pg->first = f;
    L->pg->last = f;
    L->pg->frags++;
    return f;
}

static const font_face_t *face_of(const style_t *st)
{
    return font_pick(st->font_px, st->bold);
}

static int is_blockish(const style_t *st)
{
    switch (st->display) {
    case D_BLOCK: case D_LIST_ITEM: case D_TABLE: case D_FLEX: case D_GRID:
    case D_ROW: case D_CELL:
        return 1;
    default:
        return 0;
    }
}

static int skipped(const node_t *n)
{
    const style_t *st = n->style;
    if (!st || st->display == D_NONE) return 1;
    if (st->position == POS_FIXED) return 1; /* banners, popups, toolbars */
    return 0;
}

/* ---- the inline formatting context --------------------------------------- */

static void line_end(inl_t *in)
{
    lctx_t *L = in->L;
    int h = in->asc + in->desc;
    if (h < in->min_line) h = in->min_line;
    if (in->start && in->line_first == NULL) {
        /* an empty line: only a <br> makes it take room */
        return;
    }
    if (in->cur_x > L->max_right - in->x0) {
        if (in->x0 + in->cur_x > L->max_right) L->max_right = in->x0 + in->cur_x;
    }
    if (!L->dry && in->line_first) {
        int shift = 0;
        if (in->align == TA_CENTER) shift = (in->width - in->cur_x) / 2;
        else if (in->align == TA_RIGHT) shift = in->width - in->cur_x;
        if (shift < 0) shift = 0;
        for (frag_t *f = in->line_first; f; f = f->next) {
            /* y holds the frag's ascent until now */
            if (f->kind == FR_TEXT) f->y = in->y + in->asc - f->y;
            else f->y = in->y + in->asc - f->h + in->desc / 2;
            f->x = (int16_t)(f->x + shift);
        }
    }
    in->y += h;
    in->lines++;
    in->cur_x = 0;
    in->asc = in->desc = 0;
    in->line_first = NULL;
    in->start = 1;
    in->space = 0;
}

static void line_break_forced(inl_t *in, const style_t *st)
{
    if (in->start && in->line_first == NULL) {
        /* a <br> on an empty line: a blank line of the current font */
        const font_face_t *f = face_of(st);
        in->y += f->line;
        return;
    }
    line_end(in);
}

static void place(inl_t *in, frag_t *f, int w, int asc, int desc)
{
    if (f) {
        f->x = (int16_t)(in->x0 + in->cur_x);
        f->w = (int16_t)w;
        f->y = asc; /* fixed up at line end */
        if (in->line_first == NULL) in->line_first = f;
    } else if (in->line_first == NULL && !in->L->dry) {
        /* nothing emitted (out of memory): keep going */
    }
    in->cur_x += w;
    if (asc > in->asc) in->asc = asc;
    if (desc > in->desc) in->desc = desc;
    in->start = 0;
    if (in->L->dry && in->x0 + in->cur_x > in->L->max_right) in->L->max_right = in->x0 + in->cur_x;
}

static void text_metrics(const style_t *st, const font_face_t *f, int *asc, int *desc)
{
    int line = st->line_px ? st->line_px : f->line;
    if (line < f->ascent + f->descent) line = f->ascent + f->descent;
    if (line > f->size * 2) line = f->size * 2;
    int extra = line - (f->ascent + f->descent);
    *asc = f->ascent + extra / 2;
    *desc = line - *asc;
}

/* Collapse runs of white space to one space, in place. */
static void collapse(node_t *t)
{
    char *s = t->text, *o = t->text;
    int sp = 0;
    for (int i = 0; i < t->text_len; i++) {
        char c = s[i];
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f') {
            if (!sp) *o++ = ' ';
            sp = 1;
        } else {
            *o++ = c;
            sp = 0;
        }
    }
    t->text_len = (int)(o - t->text);
    *o = 0;
    t->style = (style_t *)1; /* marked: collapsed (text nodes have no style) */
}

static frag_t *new_text(inl_t *in, const style_t *st, const font_face_t *f,
                        const char *s, int len)
{
    frag_t *fr = emit(in->L, FR_TEXT);
    if (fr) {
        fr->face = f;
        fr->text = s;
        fr->len = (int16_t)len;
        fr->color = st->color;
        fr->underline = st->underline;
        fr->strike = st->strike;
        fr->h = (int16_t)(f->ascent + f->descent);
        fr->link = in->link;
    }
    return fr;
}

static void add_text(inl_t *in, node_t *t, const style_t *st)
{
    if (st->white_space == WS_NORMAL || st->white_space == WS_NOWRAP) {
        if (t->style != (style_t *)1) collapse(t);
    }
    const font_face_t *f = face_of(st);
    int asc, desc;
    text_metrics(st, f, &asc, &desc);
    int space_w = font_glyph(f, ' ')->adv;
    int pre = (st->white_space == WS_PRE || st->white_space == WS_PRE_WRAP);
    int nowrap = (st->white_space == WS_NOWRAP || st->white_space == WS_PRE);
    const char *s = t->text, *end = t->text + t->text_len;
    frag_t *cur = NULL; /* the frag words are being appended to */
    while (s < end) {
        if (pre && *s == '\n') {
            cur = NULL;
            if (in->start) {
                in->asc = asc;
                in->desc = desc;
                in->start = 0;
                in->line_first = NULL;
                in->y += asc + desc;
                in->asc = in->desc = 0;
                in->start = 1;
            } else {
                line_end(in);
            }
            s++;
            continue;
        }
        if (*s == ' ' || (pre && *s == '\t')) {
            if (pre) {
                int w = *s == '\t' ? space_w * 4 : space_w;
                if (cur) { cur->len++; cur->w = (int16_t)(cur->w + w); in->cur_x += w; }
                else in->cur_x += w;
                in->start = 0;
            } else if (!in->start) {
                in->space = 1;
            }
            s++;
            continue;
        }
        const char *ws = s;
        while (s < end && *s != ' ' && *s != '\n' && !(pre && *s == '\t')) s++;
        int wlen = (int)(s - ws);
        int w = font_width(f, ws, wlen);
        int sp = (in->space && !in->start) ? space_w : 0;
        if (!nowrap && !in->start && in->cur_x + sp + w > in->width) {
            line_end(in);
            cur = NULL;
            sp = 0;
        }
        if (w > in->width && !nowrap) {
            /* a word longer than the line: break it where it must */
            const char *p = ws;
            while (p < s) {
                const char *q = p;
                int pw = 0;
                while (q < s) {
                    const char *r = q;
                    uint32_t cp = utf8_next(&r, s);
                    int gw = font_glyph(f, cp)->adv;
                    if (pw + gw > in->width - in->cur_x && q > p) break;
                    pw += gw;
                    q = r;
                }
                frag_t *fr = new_text(in, st, f, p, (int)(q - p));
                place(in, fr, pw, asc, desc);
                p = q;
                if (p < s) line_end(in);
            }
            cur = NULL;
            in->space = 0;
            continue;
        }
        if (sp && cur && cur->text + cur->len + 1 == ws && cur->text[cur->len] == ' ') {
            /* the same frag: the space is in the text already */
            cur->len = (int16_t)(cur->len + 1 + wlen);
            cur->w = (int16_t)(cur->w + sp + w);
            in->cur_x += sp + w;
            if (in->L->dry && in->x0 + in->cur_x > in->L->max_right) in->L->max_right = in->x0 + in->cur_x;
        } else {
            in->cur_x += sp;
            frag_t *fr = new_text(in, st, f, ws, wlen);
            place(in, fr, w, asc, desc);
            cur = fr;
        }
        if (asc > in->asc) in->asc = asc;
        if (desc > in->desc) in->desc = desc;
        in->space = 0;
        in->start = 0;
    }
}

static int attr_px(const node_t *n, const char *name)
{
    const char *v = node_attr(n, name);
    if (!v) return 0;
    int x = atoi(v);
    return x * 11 / 8; /* CSS px to device px */
}

/* A placeholder for something we do not show: an image, a frame, a video. */
static void add_atomic(inl_t *in, node_t *n, const style_t *st, const char *label)
{
    lctx_t *L = in->L;
    int w = len_px(st->width, in->width, 0);
    int h = len_px(st->height, 0, 0);
    if (w <= 0) w = attr_px(n, "width");
    if (h <= 0) h = attr_px(n, "height");
    const font_face_t *f = font_pick(st->font_px * 4 / 5 < 14 ? 14 : st->font_px * 4 / 5, 0);
    int tw = label ? font_width(f, label, (int)strlen(label)) + 12 : 40;
    if (w <= 0 && h <= 0) {
        /* no size given: one line, as wide as its caption */
        w = tw;
        h = f->line + 6;
    } else if (w <= 0) {
        w = h * 4 / 3;
    } else if (h <= 0) {
        h = w * 3 / 4;
    }
    if (w > in->width) {
        h = (int)((long)h * in->width / w);
        w = in->width;
    }
    if (h > 360) h = 360;     /* a full-screen hero image is one line of reading lost */
    if (h < f->line + 4) h = f->line + 4;
    if (w < 24) w = 24;
    if (!in->start && in->cur_x + w + (in->space ? 6 : 0) > in->width) line_end(in);
    if (in->space && !in->start) in->cur_x += 6;
    frag_t *fr = emit(L, FR_IMG);
    if (fr) {
        fr->h = (int16_t)h;
        fr->text = label;
        fr->len = label ? (int16_t)strlen(label) : 0;
        fr->face = f;
        fr->color = 0x707070;
        fr->bg = 0xEEF0F3;
        fr->link = in->link;
    }
    place(in, fr, w, h, 0);
    in->space = 0;
}

static const char *img_label(lctx_t *L, node_t *n, const char *what)
{
    const char *alt = node_attr(n, "alt");
    if (!alt || !*alt) alt = node_attr(n, "title");
    if (!alt || !*alt) alt = node_attr(n, "aria-label");
    if (!alt || !*alt) return what;
    size_t al = strlen(alt), wl = strlen(what);
    if (al > 80) al = 80;
    char *s = (char *)arena_alloc(L->a, wl + al + 3);
    if (!s) return what;
    memcpy(s, what, wl);
    s[wl] = ':';
    s[wl + 1] = ' ';
    memcpy(s + wl + 2, alt, al);
    s[wl + 2 + al] = 0;
    return s;
}

static void flush_inline(inl_t *in)
{
    if (!in->start || in->line_first) line_end(in);
}

/* Walk inline content.  Block-level descendants end the current lines and
 * are laid out as blocks; `in->y` follows them. */
static void inline_walk(inl_t *in, node_t *n, const style_t *st);

static void inline_child(inl_t *in, node_t *c, const style_t *pst)
{
    lctx_t *L = in->L;
    if (c->type == N_TEXT) {
        add_text(in, c, pst);
        return;
    }
    if (c->type != N_ELEM || skipped(c)) return;
    const style_t *st = c->style;
    if (st->hidden && c->tag != T_br) {
        /* takes room but shows nothing: skip it, room on this glass is dear */
        return;
    }
    switch (c->tag) {
    case T_br:
        line_break_forced(in, pst);
        return;
    case T_img: {
        int w = attr_px(c, "width"), h = attr_px(c, "height");
        if ((w && w <= 34) || (h && h <= 34)) return; /* icons and pixels */
        add_atomic(in, c, st, img_label(L, c, "\xd0\xba\xd0\xb0\xd1\x80\xd1\x82\xd0\xb8\xd0\xbd\xd0\xba\xd0\xb0"));
        return;
    }
    case T_svg: {
        int w = attr_px(c, "width");
        if (w == 0 || w <= 55) return; /* icons */
        add_atomic(in, c, st, "svg");
        return;
    }
    case T_picture: {
        node_t *img = NULL;
        for (node_t *k = c->first; k; k = k->next) if (k->tag == T_img) img = k;
        if (img && !skipped(img)) inline_child(in, img, st);
        return;
    }
    case T_iframe: case T_video: case T_object: case T_embed:
        if (in->L->depth > 0 || 1) {
            const char *what = c->tag == T_video ? "\xd0\xb2\xd0\xb8\xd0\xb4\xd0\xb5\xd0\xbe"
                                                 : "\xd0\xb2\xd1\x81\xd1\x82\xd0\xb0\xd0\xb2\xd0\xba\xd0\xb0";
            add_atomic(in, c, st, img_label(L, c, what));
        }
        return;
    case T_input: {
        const char *ty = node_attr(c, "type");
        if (ty && (strcmp(ty, "checkbox") == 0 || strcmp(ty, "radio") == 0)) {
            add_atomic(in, c, st, node_attr(c, "checked") ? "[x]" : "[ ]");
            return;
        }
        const char *v = node_attr(c, "value");
        if (!v || !*v) v = node_attr(c, "placeholder");
        if (!v || !*v) v = (ty && (strcmp(ty, "submit") == 0 || strcmp(ty, "button") == 0)) ? "OK" : "...";
        add_atomic(in, c, st, v);
        return;
    }
    case T_select: add_atomic(in, c, st, "\xe2\x96\xbc"); return;
    case T_textarea: add_atomic(in, c, st, "..."); return;
    default:
        break;
    }
    if (is_blockish(st) || st->floating) {
        flush_inline(in);
        node_t *saved = in->link;
        in->y += layout_block(L, c, in->x0, in->y, in->width);
        in->link = saved;
        in->start = 1;
        in->line_first = NULL;
        return;
    }
    inline_walk(in, c, st);
}

int layout_activatable(const node_t *n)
{
    if (n->type != N_ELEM) return 0;
    if (n->tag == T_a) return node_attr(n, "href") != NULL || node_attr(n, "onclick") != NULL;
    if (n->tag == T_button || n->tag == T_summary) return 1;
    if (node_attr(n, "onclick")) return 1;
    const char *role = node_attr(n, "role");
    return role && (strcmp(role, "button") == 0 || strcmp(role, "link") == 0 || strcmp(role, "tab") == 0);
}

static void add_link(page_t *pg, node_t *n)
{
    if (pg->nlinks % 64 == 0) {
        node_t **nl = (node_t **)br_realloc(pg->links, (size_t)(pg->nlinks + 64) * sizeof(node_t *));
        if (!nl) return;
        pg->links = nl;
    }
    pg->links[pg->nlinks++] = n;
}

static void set_box(lctx_t *L, node_t *n, int x, int32_t y, int w, int32_t h)
{
    if (L->dry) return;
    n->lgen = L->pg->gen;
    n->lx = (int16_t)x;
    n->lw = (int16_t)w;
    n->ly = y;
    n->lh = h;
}

static void inline_walk(inl_t *in, node_t *n, const style_t *st)
{
    node_t *saved = in->link;
    int32_t top = in->y;
    if (layout_activatable(n) && !(in->link && in->link->tag == T_a)) {
        in->link = n;
        if (!in->L->dry) add_link(in->L->pg, n);
    }
    for (node_t *c = n->first; c; c = c->next) inline_child(in, c, st);
    in->link = saved;
    /* an inline element: the lines it spans, across the whole width */
    set_box(in->L, n, in->x0, top, in->width, in->y - top + (in->start ? 0 : in->asc + in->desc));
}

/* ---- blocks -------------------------------------------------------------- */

static int clamp_margin(int m, int w)
{
    /* desktop-sized indents squeeze a 640 px column; keep them modest */
    int lim = w / 8;
    if (m > lim) m = lim;
    return m;
}

/* Lay out the children of `parent` in normal flow, at content box (x, w).
 * Returns the content height. */
static int32_t layout_flow(lctx_t *L, node_t *parent, int x, int32_t y, int w)
{
    const style_t *pst = parent->style;
    inl_t in;
    memset(&in, 0, sizeof in);
    in.L = L;
    in.x0 = x;
    in.width = w;
    in.y = y;
    in.align = pst ? pst->text_align : TA_LEFT;
    in.start = 1;
    in.link = NULL;
    for (node_t *a = parent; a; a = a->parent) {
        if (layout_activatable(a)) { in.link = a; break; }
    }
    int32_t pending = 0; /* collapsed vertical margin */
    for (node_t *c = parent->first; c; c = c->next) {
        if (c->type == N_ELEM && !skipped(c) && (is_blockish(c->style) || c->style->floating) &&
            !c->style->hidden) {
            flush_inline(&in);
            const style_t *st = c->style;
            int mt = len_px(st->margin[0], w, 0), mb = len_px(st->margin[2], w, 0);
            if (mt < 0) mt = 0;
            if (mb < 0) mb = 0;
            if (mt > 48) mt = 48;
            if (mb > 48) mb = 48;
            int32_t m = mt > pending ? mt : pending;
            if (in.y == y && parent->tag != T_body) m = mt; /* first child: no collapse through */
            in.y += m - (in.y == y ? 0 : pending);
            int32_t h = layout_block(L, c, x, in.y, w);
            in.y += h;
            pending = h > 0 || mt || mb ? mb : pending;
            in.y += pending;
            in.start = 1;
            in.line_first = NULL;
            continue;
        }
        if (c->type == N_TEXT && in.start && pending) {
            /* whitespace between blocks is not a line */
            int blank = 1;
            for (int i = 0; i < c->text_len; i++) {
                char ch = c->text[i];
                if (ch != ' ' && ch != '\n' && ch != '\t' && ch != '\r') { blank = 0; break; }
            }
            if (blank) continue;
        }
        if (c->type == N_TEXT && in.start) {
            int blank = 1;
            for (int i = 0; i < c->text_len; i++) {
                char ch = c->text[i];
                if (ch != ' ' && ch != '\n' && ch != '\t' && ch != '\r') { blank = 0; break; }
            }
            if (blank && !(pst && (pst->white_space == WS_PRE || pst->white_space == WS_PRE_WRAP))) continue;
        }
        if (c->type == N_ELEM && !skipped(c) && c->style->display == D_CONTENTS) {
            in.y += layout_flow(L, c, x, in.y, w) ; /* its children, here */
            continue;
        }
        if (in.start && pending) {
            in.y -= pending; /* the next line sits at the margin, not after it */
            in.y += pending;
            pending = 0;
        }
        inline_child(&in, c, pst ? pst : c->style);
    }
    flush_inline(&in);
    /* a trailing margin is the parent's business; drop it here */
    if (pending) in.y -= pending;
    return in.y - y;
}

/* Preferred (shrink-to-fit) width of a block's content within `avail`. */
static int measure(lctx_t *L, node_t *n, int avail)
{
    if (n->meas_gen == L->pg->gen && n->meas_avail == avail && avail > 0) return n->meas_w;
    int saved_dry = L->dry, saved_right = L->max_right;
    L->dry = 1;
    L->max_right = 0;
    layout_block(L, n, 0, 0, avail);
    int w = L->max_right;
    L->dry = saved_dry;
    L->max_right = saved_right;
    if (w > avail) w = avail;
    n->meas_avail = (int16_t)avail;
    n->meas_w = (int16_t)w;
    n->meas_gen = L->pg->gen;
    return w;
}

typedef struct {
    node_t *n;
    int w;
    int grow;
} item_t;

static int32_t layout_items_row(lctx_t *L, item_t *it, int count, int x, int32_t y, int w)
{
    /* place items left to right, wrapping; grow fills each row */
    int32_t top = y;
    int i = 0;
    while (i < count) {
        int j = i, used = 0, grows = 0;
        while (j < count) {
            int need = it[j].w + (j > i ? GAP : 0);
            if (j > i && used + need > w) break;
            used += need;
            grows += it[j].grow;
            j++;
        }
        int spare = w - used;
        int32_t row_h = 0;
        int cx = x;
        for (int k = i; k < j; k++) {
            int iw = it[k].w;
            if (grows > 0 && spare > 0) iw += spare * it[k].grow / grows;
            if (j - i == 1) iw = iw > w ? w : iw;
            int32_t h = layout_block(L, it[k].n, cx, y, iw);
            if (h > row_h) row_h = h;
            cx += iw + GAP;
        }
        y += row_h;
        if (j < count && row_h > 0) y += GAP / 2;
        i = j;
    }
    return y - top;
}

static int32_t layout_flex(lctx_t *L, node_t *n, int x, int32_t y, int w)
{
    const style_t *st = n->style;
    /* text directly inside the container: treat it as ordinary flow */
    for (node_t *c = n->first; c; c = c->next) {
        if (c->type == N_TEXT) {
            for (int i = 0; i < c->text_len; i++) {
                char ch = c->text[i];
                if (ch != ' ' && ch != '\n' && ch != '\t' && ch != '\r') return layout_flow(L, n, x, y, w);
            }
        }
    }
    int count = 0;
    for (node_t *c = n->first; c; c = c->next) {
        if (c->type == N_ELEM && !skipped(c) && !c->style->hidden) count++;
    }
    if (count == 0) return 0;
    item_t stackbuf[32];
    item_t *it = count <= 32 ? stackbuf : (item_t *)br_malloc((size_t)count * sizeof(item_t));
    if (!it) return layout_flow(L, n, x, y, w);
    int k = 0;
    for (node_t *c = n->first; c; c = c->next) {
        if (c->type == N_ELEM && !skipped(c) && !c->style->hidden) it[k++].n = c;
    }
    /* order: stable sort by the order property */
    for (int i = 1; i < count; i++) {
        item_t t = it[i];
        int j = i - 1;
        while (j >= 0 && it[j].n->style->order > t.n->style->order) { it[j + 1] = it[j]; j--; }
        it[j + 1] = t;
    }
    int32_t h;
    if (st->display == D_FLEX && !st->flex_row) {
        /* a column: items are blocks, one under the other */
        h = 0;
        for (int i = 0; i < count; i++) {
            int32_t ih = layout_block(L, it[i].n, x, y + h, w);
            h += ih;
            if (ih > 0 && i + 1 < count) h += GAP / 2;
        }
    } else {
        int cols = st->display == D_GRID ? st->grid_cols : 0;
        if (cols > 1) {
            int colw = (w - GAP * (cols - 1)) / cols;
            while (cols > 1 && colw < MIN_COL * 3 / 2) {
                cols--;
                colw = (w - GAP * (cols - 1)) / cols;
            }
            for (int i = 0; i < count; i++) { it[i].w = colw; it[i].grow = 0; }
        } else {
            for (int i = 0; i < count; i++) {
                const style_t *cs = it[i].n->style;
                int iw = len_px(cs->width, w, -1);
                if (iw < 0) iw = len_px(cs->flex_basis, w, -1);
                if (iw < 0 || iw > w) iw = measure(L, it[i].n, w);
                int mx = len_px(cs->max_width, w, -1);
                if (mx > 0 && iw > mx) iw = mx;
                int mn = len_px(cs->min_width, w, 0);
                if (mn > iw) iw = mn > w ? w : mn;
                if (iw < 8) iw = 8;
                it[i].w = iw;
                it[i].grow = cs->flex_grow;
            }
            /* a narrow item beside a wide one is a sidebar: keep the main
             * one readable by giving it the row when it would be squeezed */
            for (int i = 0; i < count; i++) {
                if (it[i].w > w * 2 / 3 && it[i].grow == 0) it[i].grow = 1;
            }
        }
        h = layout_items_row(L, it, count, x, y, w);
    }
    if (it != stackbuf) br_free(it);
    return h;
}

static void collect_rows(node_t *n, node_t **rows, int *nr, int max)
{
    for (node_t *c = n->first; c && *nr < max; c = c->next) {
        if (c->type != N_ELEM || skipped(c)) continue;
        if (c->tag == T_tr || c->style->display == D_ROW) rows[(*nr)++] = c;
        else if (c->tag == T_thead || c->tag == T_tbody || c->tag == T_tfoot) collect_rows(c, rows, nr, max);
    }
}

static int32_t layout_table(lctx_t *L, node_t *n, int x, int32_t y, int w)
{
    node_t *rows[512];
    int nr = 0;
    collect_rows(n, rows, &nr, 512);
    if (nr == 0) return layout_flow(L, n, x, y, w);
    int ncol = 0;
    for (int r = 0; r < nr; r++) {
        int c = 0;
        for (node_t *td = rows[r]->first; td; td = td->next) {
            if (td->type == N_ELEM && !skipped(td)) c++;
        }
        if (c > ncol) ncol = c;
    }
    if (ncol > 16) ncol = 16;
    int32_t top = y;
    /* captions first */
    for (node_t *c = n->first; c; c = c->next) {
        if (c->tag == T_caption && !skipped(c)) y += layout_block(L, c, x, y, w);
    }
    if (ncol <= 1 || w / ncol < MIN_COL / 2) {
        /* too many columns for the glass: every cell is a block */
        for (int r = 0; r < nr; r++) {
            for (node_t *td = rows[r]->first; td; td = td->next) {
                if (td->type == N_ELEM && !skipped(td)) y += layout_block(L, td, x, y, w);
            }
            y += 4;
        }
        return y - top;
    }
    /* column widths from content: narrow columns keep their width, the rest
     * share what is left in proportion to how much they want */
    int want[16] = {0};
    for (int r = 0; r < nr && r < 40; r++) {
        int c = 0;
        for (node_t *td = rows[r]->first; td && c < ncol; td = td->next) {
            if (td->type != N_ELEM || skipped(td)) continue;
            int m = measure(L, td, w);
            if (m > want[c]) want[c] = m;
            c++;
        }
    }
    int total = 0;
    for (int c = 0; c < ncol; c++) total += want[c] + 1;
    int avail = w - GAP * (ncol - 1);
    int colw[16];
    if (total <= avail) {
        int spare = avail - total;
        for (int c = 0; c < ncol; c++) colw[c] = want[c] + 1 + spare * (want[c] + 1) / (total ? total : 1);
    } else {
        int small = 0, nsmall = 0;
        int fair = avail / ncol;
        for (int c = 0; c < ncol; c++) if (want[c] < fair) { small += want[c] + 1; nsmall++; }
        int rest = avail - small, big = total - small;
        for (int c = 0; c < ncol; c++) {
            colw[c] = want[c] < fair ? want[c] + 1 : (int)((long)rest * (want[c] + 1) / (big ? big : 1));
            if (colw[c] < 24) colw[c] = 24;
        }
    }
    for (int r = 0; r < nr; r++) {
        int cx = x, c = 0;
        int32_t row_h = 0;
        for (node_t *td = rows[r]->first; td && c < ncol; td = td->next) {
            if (td->type != N_ELEM || skipped(td)) continue;
            int span = 1;
            const char *cs = node_attr(td, "colspan");
            if (cs) span = atoi(cs);
            if (span < 1) span = 1;
            int cw = 0;
            for (int s = 0; s < span && c < ncol; s++, c++) cw += colw[c] + (s ? GAP : 0);
            int32_t h = layout_block(L, td, cx, y, cw);
            if (h > row_h) row_h = h;
            cx += cw + GAP;
        }
        y += row_h + 2;
    }
    return y - top;
}

static void list_marker(lctx_t *L, node_t *n, int x, int32_t y)
{
    const style_t *st = n->style;
    if (st->list_style == LS_NONE || L->dry) return;
    char buf[16];
    const char *m;
    if (st->list_style == LS_DECIMAL) {
        int idx = 1;
        if (n->parent) {
            const char *start = node_attr(n->parent, "start");
            if (start) idx = atoi(start);
        }
        for (node_t *p = n->prev; p; p = p->prev) {
            if (p->type == N_ELEM && p->style && p->style->display == D_LIST_ITEM) idx++;
        }
        int k = 0, v = idx < 0 ? 0 : idx;
        char t[8];
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 7);
        int o = 0;
        while (k) buf[o++] = t[--k];
        buf[o++] = '.';
        buf[o] = 0;
        m = buf;
    } else {
        m = st->list_style == LS_SQUARE ? "\xe2\x96\xaa" : st->list_style == LS_CIRCLE ? "\xe2\x97\xa6" : "\xe2\x80\xa2";
    }
    const font_face_t *f = face_of(st);
    int mw = font_width(f, m, (int)strlen(m));
    frag_t *fr = emit(L, FR_TEXT);
    if (!fr) return;
    size_t ml = strlen(m);
    char *keep = (char *)arena_alloc(L->a, ml + 1);
    if (!keep) return;
    memcpy(keep, m, ml + 1);
    fr->face = f;
    fr->text = keep;
    fr->len = (int16_t)ml;
    fr->color = st->color;
    fr->x = (int16_t)(x - mw - f->size / 3);
    int asc, desc;
    text_metrics(st, f, &asc, &desc);
    fr->y = y; /* frags hold the top of their text box, as line_end leaves them */
    fr->w = (int16_t)mw;
    fr->h = (int16_t)(f->ascent + f->descent);
}

/* A block-level box at (x, y), `w` wide including its margins.  Returns
 * its height without margins. */
static int32_t layout_block(lctx_t *L, node_t *n, int x, int32_t y, int w)
{
    const style_t *st = n->style;
    if (!st) return 0;
    if (L->depth > 60) return 0;
    L->depth++;
    /* horizontal margins and width */
    int ml = len_px(st->margin[3], w, 0), mr = len_px(st->margin[1], w, 0);
    int auto_l = st->margin[3].set && st->margin[3].v == LEN_AUTO;
    int auto_r = st->margin[1].set && st->margin[1].v == LEN_AUTO;
    if (auto_l) ml = 0;
    if (auto_r) mr = 0;
    if (ml < 0) ml = 0;
    if (mr < 0) mr = 0;
    ml = clamp_margin(ml, w);
    mr = clamp_margin(mr, w);
    int bw = len_px(st->width, w, -1);
    int maxw = len_px(st->max_width, w, -1);
    int avail = w - ml - mr;
    if (bw < 0 || bw > avail) bw = avail;
    if (maxw > 0 && bw > maxw) bw = maxw;
    if (bw < 40 && avail >= 40 && st->display != D_INLINE_BLOCK) {
        /* a box squeezed to nothing on this width: give it the line */
        bw = avail;
    }
    int bx = x + ml;
    if (auto_l && auto_r) bx = x + ml + (avail - bw) / 2;
    else if (auto_l) bx = x + w - mr - bw;
    int pt = len_px(st->padding[0], w, 0), pr = len_px(st->padding[1], w, 0);
    int pb = len_px(st->padding[2], w, 0), pl = len_px(st->padding[3], w, 0);
    if (pt < 0) pt = 0;
    if (pr < 0) pr = 0;
    if (pb < 0) pb = 0;
    if (pl < 0) pl = 0;
    pl = clamp_margin(pl, bw);
    pr = clamp_margin(pr, bw);
    if (pt > 40) pt = 40;
    if (pb > 40) pb = 40;
    int border = st->border_w ? 1 : 0;
    frag_t *box = NULL;
    if ((st->has_bg && st->bg != 0xFFFFFF) || border) {
        box = emit(L, FR_BOX);
        if (box) {
            box->x = (int16_t)bx;
            box->y = y;
            box->w = (int16_t)bw;
            box->has_bg = st->has_bg;
            box->bg = st->bg;
            box->border = (uint8_t)border;
            box->color = st->border_color ? st->border_color : 0xC8C8C8;
        }
    }
    int cx = bx + pl + border, cw = bw - pl - pr - 2 * border;
    if (cw < 20) cw = 20;
    int32_t cy = y + pt + border;
    int32_t ch;
    if (!L->dry && layout_activatable(n)) add_link(L->pg, n);
    if (st->display == D_LIST_ITEM) list_marker(L, n, cx, cy);
    if (st->display == D_FLEX || st->display == D_GRID) ch = layout_flex(L, n, cx, cy, cw);
    else if (st->display == D_TABLE) ch = layout_table(L, n, cx, cy, cw);
    else if (n->tag == T_hr) ch = 0;
    else ch = layout_flow(L, n, cx, cy, cw);
    int32_t h = ch + pt + pb + 2 * border;
    if (ch == 0 && !border && !(st->has_bg && n->tag == T_hr)) h = 0; /* empty: no room */
    if (n->tag == T_hr) {
        h = 2;
        if (box) { box->has_bg = 1; box->bg = box->color; box->border = 0; }
    }
    if (box) box->h = (int16_t)(h > 32000 ? 32000 : h);
    set_box(L, n, bx, y, bw, h);
    if (L->dry && bx + bw > L->max_right && (st->has_bg || border) && ch > 0) {
        /* a visible box counts as wide as it is drawn */
    }
    L->depth--;
    return h;
}

static uint16_t s_gen;

int layout_page(page_t *pg, doc_t *doc, int width)
{
    memset(pg, 0, sizeof *pg);
    pg->width = width;
    if (++s_gen == 0) s_gen = 1;
    pg->gen = s_gen;
    lctx_t L;
    memset(&L, 0, sizeof L);
    L.pg = pg;
    L.a = &pg->arena;
    node_t *root = doc->body ? doc->body : (doc->html ? doc->html : doc->root);
    if (root->type == N_DOC) {
        /* no <body>: lay out the document node's children */
        static style_t s_root;
        memset(&s_root, 0, sizeof s_root);
        s_root.display = D_BLOCK;
        s_root.font_px = 22;
        s_root.color = 0x1A1A1A;
        root->style = &s_root;
    }
    int margin = 10;
    pg->height = layout_block(&L, root, margin, margin, width - 2 * margin) + 2 * margin;
    return 0;
}

void layout_free(page_t *pg)
{
    arena_free(&pg->arena);
    br_free(pg->links);
    memset(pg, 0, sizeof *pg);
}
