/*
 * mo - the list of a frame, what is different in it, and getting that on the
 * glass.  See mo.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "mo_i.h"

#pragma GCC optimize("O3")

/* ---- arithmetic ---------------------------------------------------------- */

#define PI 3.14159265f

float mo_sin(float x)
{
    x -= 2 * PI * (float)mo_floor(x / (2 * PI) + 0.5f);
    if (x > PI / 2) x = PI - x;
    if (x < -PI / 2) x = -PI - x;
    const float q = x * x;
    return x * (1 - q / 6 * (1 - q / 20 * (1 - q / 42 * (1 - q / 72))));
}

float mo_exp(float x)
{
    if (x < -80) return 0;
    if (x > 80) x = 80;
    const int   k = mo_floor(x * 1.44269504f + 0.5f);
    const float r = x - (float)k * 0.693147181f;
    union { uint32_t u; float f; } two = {(uint32_t)(k + 127) << 23};
    return two.f * (1 + r * (1 + r / 2 * (1 + r / 3 * (1 + r / 4 * (1 + r / 5)))));
}

/*
 * x'' = -w^2 x - 2 z w x', solved over one sixtieth: a matrix that takes the
 * distance and the speed to the next ones.  Exact, so nothing depends on how
 * the steps fall.
 */
mo_feel_t mo_feel(float period, float z, float eps)
{
    const float t = 1.0f / 60, w = 2 * PI / period;
    mo_feel_t   f;
    f.eps = eps;
    if (z < 0.995f) {
        const float d = w * mo_sqrt(1 - z * z), e = mo_exp(-z * w * t);
        const float sn = mo_sin(d * t), cs = mo_sin(d * t + PI / 2), k = z * w / d;
        f.a = e * (cs + k * sn), f.b = e * sn / d;
        f.c = -e * sn * w * w / d, f.d = e * (cs - k * sn);
    } else {
        const float e = mo_exp(-w * t);
        f.a = e * (1 + w * t), f.b = e * t;
        f.c = -e * w * w * t, f.d = e * (1 - w * t);
    }
    return f;
}

static int s_steps = 1;
int mo_steps(void) { return s_steps; }

AG_HOT bool mo_run(mo_spring_t *s, const mo_feel_t *f)
{
    if (s->x == s->to && s->v == 0) return false;
    for (int i = 0; i < s_steps; i++) {
        const float x = s->x - s->to, v = s->v;
        s->x = s->to + f->a * x + f->b * v;
        s->v = f->c * x + f->d * v;
    }
    if (mo_abs(s->x - s->to) < f->eps && mo_abs(s->v) < f->eps * 20) {
        mo_set(s, s->to); /* there, exactly: "almost" would be drawn for ever */
        return false;
    }
    return true;
}

/* ---- the list ------------------------------------------------------------ */

#define NODES   256
#define LETTERS 4096
#define NODES_SMALL   160 /* the most any screen of GLIDE has is 120 */
#define LETTERS_SMALL 1536
#define HASH    1024u /* a power of two */

typedef struct {
    int       count, letters;
    char     *text;
    mo_node_t n[];
} list_t;

static list_t  *s_list[2];
static int      s_cur;
static int16_t *s_hash;
static int16_t *s_was; /* a node of this frame -> the same one in the last, or -1 */
static uint8_t *s_kept;
static int      s_nodes, s_letters; /* room in a list */

mo_view_t  mo_view;
mo_stats_t mo_stats;
uint16_t  *mo_times, *mo_shadow;
int        mo_w, mo_h;
bool       mo_all, mo_two_cores = true, mo_small;

static bool s_fresh; /* nothing on the glass is ours */

uint32_t mo_now(void) { return (uint32_t)ag_api()->time->us(); }
void     mo_repaint(void) { s_fresh = true; }

void mo_begin(void)
{
    s_cur ^= 1;
    s_list[s_cur]->count = s_list[s_cur]->letters = 0;
    mo_view = (mo_view_t){0, 0, 1, 1, 0, 0, (int16_t)mo_w, (int16_t)mo_h};
}

static int16_t cut(int v, int lo, int hi) { return (int16_t)(v < lo ? lo : v > hi ? hi : v); }

/* A place for a shape that would touch x0..x1, y0..y1, or NULL when it is not seen. */
static mo_node_t *add(uint32_t id, int kind, float a, float x0, float y0, float x1, float y1)
{
    list_t *l = s_list[s_cur];
    const int k = (int)(mo_01(a * mo_view.a) * 255 + 0.5f);
    if (k < 4 || l->count >= s_nodes) return NULL;
    const mo_view_t *v = &mo_view;
    const int16_t bx0 = cut(mo_floor(x0), v->x0, v->x1), bx1 = cut(mo_ceil(x1), v->x0, v->x1);
    const int16_t by0 = cut(mo_floor(y0), v->y0, v->y1), by1 = cut(mo_ceil(y1), v->y0, v->y1);
    if (bx0 >= bx1 || by0 >= by1) return NULL;
    mo_node_t *n = &l->n[l->count++];
    memset(n, 0, sizeof(*n));
    n->id = id, n->kind = (uint8_t)kind, n->a = (uint8_t)k;
    n->cx0 = v->x0, n->cy0 = v->y0, n->cx1 = v->x1, n->cy1 = v->y1;
    n->bx0 = bx0, n->by0 = by0, n->bx1 = bx1, n->by1 = by1;
    return n;
}

void mo_grad(uint32_t id, float x, float y, float w, float h, float r, uint32_t rgb, uint32_t rgb2, float a)
{
    const mo_view_t *v = &mo_view;
    x = v->ox + x * v->s, y = v->oy + y * v->s, w *= v->s, h *= v->s;
    if (w <= 0 || h <= 0) return;
    mo_node_t *n = add(id, MO_BOX, a, x, y, x + w, y + h);
    if (n) n->x = x, n->y = y, n->w = w, n->h = h, n->r = r * v->s, n->rgb = rgb, n->rgb2 = rgb2;
}

void mo_box(uint32_t id, float x, float y, float w, float h, float r, uint32_t rgb, float a)
{
    mo_grad(id, x, y, w, h, r, rgb, rgb, a);
}

void mo_ring(uint32_t id, float x, float y, float w, float h, float r, float t, uint32_t rgb, float a)
{
    const mo_view_t *v = &mo_view;
    x = v->ox + x * v->s, y = v->oy + y * v->s, w *= v->s, h *= v->s;
    if (w <= 0 || h <= 0) return;
    mo_node_t *n = add(id, MO_RING, a, x, y, x + w, y + h);
    if (n) n->x = x, n->y = y, n->w = w, n->h = h, n->r = r * v->s, n->s = t, n->rgb = rgb;
}

float mo_text_w(const mo_font_t *f, const char *s)
{
    int w = 0;
    for (; *s; s++) {
        uint8_t c = (uint8_t)*s;
        if (c < f->first || c > f->last) c = f->first;
        w += mo_glyph(f, c - f->first).adv;
    }
    return (float)w;
}

void mo_text(uint32_t id, const mo_font_t *f, const char *s, float x, float y, uint32_t rgb, float a, int align)
{
    if (!*s) return;
    const mo_view_t *v = &mo_view;
    const float w = mo_text_w(f, s);
    if (align) x -= align == 1 ? w * 0.5f : w;
    /* At rest letters stand on whole pixels; what moves them is the view. */
    x = v->ox + mo_round(x) * v->s, y = v->oy + mo_round(y) * v->s;
    list_t *l = s_list[s_cur];
    const size_t len = strlen(s) + 1;
    if ((size_t)l->letters + len > (size_t)s_letters) return;
    mo_node_t *n = add(id, MO_TEXT, a, x - 3, y - (float)f->asc * v->s - 1, x + w * v->s + 4,
                       y + (float)f->desc * v->s + 1);
    if (!n) return;
    n->x = x, n->y = y, n->w = w * v->s, n->s = v->s, n->res = f, n->rgb = rgb;
    n->text = memcpy(l->text + l->letters, s, len);
    l->letters += (int)len;
    n->hash = 2166136261u;
    for (; *s; s++) n->hash = (n->hash ^ (uint8_t)*s) * 16777619u;
}

void mo_icon(uint32_t id, const mo_mask_t *m, float x, float y, float size, uint32_t rgb, float a)
{
    const mo_view_t *v = &mo_view;
    const float s = size * v->s / (float)m->w, w = (float)m->w * s, h = (float)m->h * s;
    x = v->ox + x * v->s - w * 0.5f, y = v->oy + y * v->s - h * 0.5f;
    mo_node_t *n = add(id, MO_ICON, a, x - 1, y - 1, x + w + 1, y + h + 1);
    if (n) n->x = x, n->y = y, n->w = w, n->h = h, n->s = s, n->res = m, n->rgb = rgb;
}

/* ---- what is different --------------------------------------------------- */

#define CELL  16
#define BANDS 48
static uint32_t s_dirty[BANDS], s_late[BANDS]; /* a bit for every 16 columns */
static int      s_bands;

static void mark(uint32_t *d, int x0, int y0, int x1, int y1)
{
    if (x0 >= x1 || y0 >= y1) return;
    const uint32_t m = (0xFFFFFFFFu << (x0 / CELL)) & (0xFFFFFFFFu >> (31 - (x1 - 1) / CELL));
    for (int b = y0 / CELL; b <= (y1 - 1) / CELL; b++) d[b] |= m;
}
static void mark_node(uint32_t *d, const mo_node_t *n) { mark(d, n->bx0, n->by0, n->bx1, n->by1); }

typedef struct { int x0, y0, x1, y1; } area_t;

/* Where a box is solid whatever its corners are; empty when it is not opaque. */
static area_t inside(const mo_node_t *n)
{
    area_t o = {0, 0, 0, 0};
    if (n->kind != MO_BOX || n->a != 255) return o;
    const float r = mo_min(n->r, mo_min(n->w, n->h) * 0.5f), in = r > 0 ? r * 0.3f + 1 : 0;
    o.x0 = mo_ceil(n->x + in), o.y0 = mo_ceil(n->y + in);
    o.x1 = mo_floor(n->x + n->w - in), o.y1 = mo_floor(n->y + n->h - in);
    if (o.x0 < n->cx0) o.x0 = n->cx0;
    if (o.y0 < n->cy0) o.y0 = n->cy0;
    if (o.x1 > n->cx1) o.x1 = n->cx1;
    if (o.y1 > n->cy1) o.y1 = n->cy1;
    return o;
}

/* The cells wholly within `a`. */
static uint32_t cells(const area_t *a, int b)
{
    int y1 = (b + 1) * CELL, x1 = a->x1;
    if (y1 > mo_h) y1 = mo_h;
    if (b * CELL < a->y0 || y1 > a->y1) return 0;
    if (x1 >= mo_w) x1 = (mo_w + CELL - 1) / CELL * CELL;
    const int l = (a->x0 + CELL - 1) / CELL, r = x1 / CELL;
    return l >= r ? 0 : (0xFFFFFFFFu << l) & (0xFFFFFFFFu >> (32 - r));
}

static bool same(const mo_node_t *a, const mo_node_t *b)
{
    return a->kind == b->kind && a->a == b->a && a->rgb == b->rgb && a->rgb2 == b->rgb2 && a->hash == b->hash &&
           a->res == b->res && a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h && a->r == b->r &&
           a->s == b->s && a->cx0 == b->cx0 && a->cy0 == b->cy0 && a->cx1 == b->cx1 && a->cy1 == b->cy1;
}

static AG_HOT void differ(void)
{
    const list_t *c = s_list[s_cur], *o = s_list[s_cur ^ 1];
    memset(s_dirty, 0, sizeof(s_dirty));
    if (s_fresh || mo_all) {
        mark(s_dirty, 0, 0, mo_w, mo_h);
        s_fresh = false;
        return;
    }
    memset(s_late, 0, sizeof(s_late));
    memset(s_hash, 0xFF, HASH * sizeof(int16_t));
    for (int i = 0; i < o->count; i++) {
        uint32_t h = o->n[i].id * 2654435761u >> 22;
        while (s_hash[h] >= 0) h = (h + 1) & (HASH - 1);
        s_hash[h] = (int16_t)i;
        s_kept[i] = 0;
    }
    for (int i = 0; i < c->count; i++) {
        const uint32_t id = c->n[i].id;
        uint32_t h = id * 2654435761u >> 22;
        s_was[i] = -1;
        for (; s_hash[h] >= 0; h = (h + 1) & (HASH - 1))
            if (o->n[s_hash[h]].id == id) {
                s_was[i] = s_hash[h];
                s_kept[s_hash[h]] = 1;
                break;
            }
    }
    /*
     * From the bottom up, both lists in step.  An opaque box that is in both
     * frames hides whatever changed below it, so there the cells found so far
     * are taken back; and moving, it changes only along its edges.
     */
    int at = 0;
    for (int i = 0; i < c->count; i++) {
        const mo_node_t *n = &c->n[i];
        if (s_was[i] < 0) { mark_node(s_dirty, n); continue; }
        const mo_node_t *p = &o->n[s_was[i]];
        if (s_was[i] < at) { /* went under something it was above */
            mark_node(s_late, n), mark_node(s_late, p);
            continue;
        }
        for (; at < s_was[i]; at++)
            if (!s_kept[at]) mark_node(s_dirty, &o->n[at]);
        at++;
        const bool eq = same(n, p);
        area_t a = inside(n), b = inside(p);
        if (a.x0 < b.x0) a.x0 = b.x0;
        if (a.y0 < b.y0) a.y0 = b.y0;
        if (a.x1 > b.x1) a.x1 = b.x1;
        if (a.y1 > b.y1) a.y1 = b.y1;
        const bool solid = a.x0 < a.x1 && a.y0 < a.y1;
        const bool still = solid && n->rgb == p->rgb && n->rgb2 == p->rgb2 &&
                           (n->rgb == n->rgb2 || (n->y == p->y && n->h == p->h));
        uint32_t mine[BANDS];
        if (!eq) memset(mine, 0, sizeof(mine)), mark_node(mine, n), mark_node(mine, p);
        for (int k = 0; k < s_bands; k++) {
            const uint32_t in = solid ? cells(&a, k) : 0;
            s_dirty[k] &= ~in;
            if (!eq) s_dirty[k] |= still ? mine[k] & ~in : mine[k];
        }
    }
    for (; at < o->count; at++)
        if (!s_kept[at]) mark_node(s_dirty, &o->n[at]);
    for (int k = 0; k < s_bands; k++) s_dirty[k] |= s_late[k];
}

/* ---- drawing and sending ------------------------------------------------- */

typedef struct { int16_t x0, x1, y0, y1; } run_t;
static run_t s_runs[BANDS * 8];
static int   s_run_n;

/*
 * Pieces lie along rows, or, on a panel that says where its scan is and scans
 * by columns, along columns: `s_tall`.  Below, a band is one row of cells or
 * one column of them, and l..r are the cells along it.
 */
static bool s_tall;

/* Neighbours of one length become one piece while it fits the buffer: a shape
 * has rows to work out in every piece it crosses, and every piece is a write. */
static int s_piece; /* pixels in a buffer */
#define PIECE_DIP 48         /* across the scan: it has to be past all of a piece */
static void add_run(int l, int r, int b)
{
    if (s_run_n >= BANDS * 8) return;
    const int len = s_tall ? mo_h : mo_w, all = s_tall ? mo_w : mo_h;
    const int a0 = l * CELL, a1 = r * CELL < len ? r * CELL : len, b0 = b * CELL, b1 = b0 + CELL < all ? b0 + CELL : all;
    if (s_run_n) {
        run_t    *q = &s_runs[s_run_n - 1];
        const int wide = s_tall ? b1 - q->x0 : b1 - q->y0;
        if (wide <= PIECE_DIP && wide * (a1 - a0) <= s_piece &&
            (s_tall ? q->x1 == b0 && q->y0 == a0 && q->y1 == a1 : q->y1 == b0 && q->x0 == a0 && q->x1 == a1)) {
            if (s_tall) q->x1 = (int16_t)b1;
            else q->y1 = (int16_t)b1;
            return;
        }
    }
    s_runs[s_run_n++] = s_tall ? (run_t){(int16_t)b0, (int16_t)b1, (int16_t)a0, (int16_t)a1}
                               : (run_t){(int16_t)a0, (int16_t)a1, (int16_t)b0, (int16_t)b1};
}

/*
 * Cells into runs.  A new window on the panel costs what seven cells do on
 * the wire (360 us against 51, an ST7789 at 80 MHz on the S3-CAM), so a
 * smaller gap is sent through, and runs beside one another take the same
 * length when that is cheaper than a window: the panel then goes on in the
 * one it has.
 */
#define WINDOW 7
static void find_runs(void)
{
    static uint32_t turned[32];
    static struct { int8_t l, r, b; } p[BANDS * 8];
    const uint32_t *d = s_dirty;
    int             bands = s_bands, n = 0;
    if (s_tall) {
        bands = (mo_w + CELL - 1) / CELL;
        memset(turned, 0, sizeof(turned));
        for (int b = 0; b < s_bands; b++)
            for (uint32_t m = s_dirty[b]; m; m &= m - 1) turned[__builtin_ctz(m)] |= 1u << b;
        d = turned;
    }
    s_run_n = 0;
    int first = 0; /* of the runs that now share their length */
    int prev_band = -2, prev_n = 0;
    for (int b = 0; b < bands; b++) {
        uint32_t m = d[b];
        if (!m) continue;
        const int start = n;
        while (m && n < BANDS * 8) {
            const int l = __builtin_ctz(m);
            int r = l;
            for (int k = l, gap = 0; k < 32 && gap < WINDOW; k++) {
                if (m >> k & 1) r = k + 1, gap = 0;
                else gap++;
            }
            p[n].l = (int8_t)l, p[n].r = (int8_t)r, p[n].b = (int8_t)b, n++;
            m = r >= 32 ? 0 : m & (0xFFFFFFFFu << r);
        }
        const int k = n - start;
        bool joined = false;
        if (k == 1 && prev_n == 1 && prev_band == b - 1) {
            const int l = p[start].l < p[start - 1].l ? p[start].l : p[start - 1].l;
            const int r = p[start].r > p[start - 1].r ? p[start].r : p[start - 1].r;
            const int more = (r - l - (p[start].r - p[start].l)) + (r - l - (p[start - 1].r - p[start - 1].l)) * (start - first);
            if (more <= WINDOW) {
                for (int i = first; i <= start; i++) p[i].l = (int8_t)l, p[i].r = (int8_t)r;
                joined = true;
            }
        }
        if (!joined) first = start;
        prev_band = b, prev_n = k;
    }
    if (!n) return;

    /* Many windows can cost more than one around them all. */
    int cost = 0, l = 32, r = 0;
    for (int i = 0; i < n; i++) {
        cost += p[i].r - p[i].l;
        if (!i || p[i - 1].l != p[i].l || p[i - 1].r != p[i].r || p[i - 1].b + 1 != p[i].b) cost += WINDOW;
        if (p[i].l < l) l = p[i].l;
        if (p[i].r > r) r = p[i].r;
    }
    const int b0 = p[0].b, b1 = p[n - 1].b + 1;
    if (n > 1 && (r - l) * (b1 - b0) + WINDOW < cost) {
        for (int b = b0; b < b1; b++) add_run(l, r, b);
    } else {
        for (int i = 0; i < n; i++) add_run(p[i].l, p[i].r, p[i].b);
    }
}

static AG_HOT void draw_run(int i, uint16_t *buf)
{
    const run_t *r = &s_runs[i];
    const list_t *l = s_list[s_cur];
    mo_part_t p = {buf, r->x0, r->y0, r->x1, r->y1, r->x1 - r->x0};
    int k = l->count - 1;
    for (; k > 0; k--) { /* nothing below the topmost box that hides it all */
        const mo_node_t *n = &l->n[k];
        if (n->kind != MO_BOX || n->a != 255 || n->bx0 > p.x0 || n->bx1 < p.x1 || n->by0 > p.y0 || n->by1 < p.y1)
            continue;
        const area_t a = inside(n);
        if (a.x0 <= p.x0 && a.x1 >= p.x1 && a.y0 <= p.y0 && a.y1 >= p.y1) break;
    }
    for (; k < l->count; k++) mo_draw_node(&l->n[k], &p);
}

/*
 * The panel's own clock.  It shows the glass line by line, some sixty times a
 * second but not exactly, and what is written across the line being shown is
 * seen half old, half new.  With a clock of our own, 60.0 against its 59.5,
 * that seam crept over the screen once in two seconds and every so often a
 * picture was shown twice (31 Dec 2026).
 *
 * So: a frame begins when the panel's does, and a piece is sent only when the
 * scan has gone past it.  The writing then follows the scan, and there is
 * nearly a whole refresh until the scan comes round again.
 *
 * Times are in 1/256 us.  Without a panel that tells, the period is a
 * sixtieth of a second and nothing waits.
 */
#define MARGIN 20 /* lines behind the scan; what is not known about it is less */
bool               mo_sync = true;
static ag_handle_t s_panel = -1;
static uint64_t    s_vs;                          /* when this frame began */
static uint32_t    s_period = MO_TICK_US * 256u;
static uint16_t    s_lines;                       /* of a refresh; 0: it does not tell */
static uint64_t    s_asked;                       /* us */

static uint64_t now256(void) { return (uint64_t)ag_api()->time->us() * 256; }

/* Where the scan is and when; false when it cannot tell at the moment. */
static bool ask(ag_scan_t *q, uint64_t *at)
{
    q->flags = AG_SCAN_STRIPS, q->line = 0;
    if (ag_dev_ioctl(s_panel, AG_IOC_DISPLAY_SCAN, q, sizeof(*q)) != AG_OK) return false;
    *at = now256() - 110 * 256; /* the driver asks twice, and this is the line of the first time */
    return q->line != 0;
}

static void follow(void)
{
    ag_scan_t q;
    uint64_t  at;
    if (!s_lines || (s_asked && ag_api()->time->us() - s_asked < 100000) || !ask(&q, &at)) return;
    /* how far the refresh began from where it should have, to the nearest */
    int64_t e = (int64_t)(at - (uint64_t)s_period * q.line / s_lines - s_vs) % (int64_t)s_period;
    if (e > (int64_t)s_period / 2) e -= s_period;
    if (e < -(int64_t)s_period / 2) e += s_period;
    const int32_t frames = (int32_t)((ag_api()->time->us() - s_asked) * 256 / s_period);
    if (s_asked && frames < 120) {
        const uint32_t p = (uint32_t)((int32_t)s_period + (int32_t)e / (4 * frames));
        if (p > 15000u * 256 && p < 19000u * 256) s_period = p;
    }
    const uint32_t us = (uint32_t)((e < 0 ? -e : e) / 256);
    if (s_asked && us > mo_stats.off_us) mo_stats.off_us = us;
    s_vs += (uint64_t)(us > 400 ? e : e / 2);
    s_asked = ag_api()->time->us();
}

static void find_panel(void)
{
    ag_devinfo_t d;
    ag_scan_t    q;
    uint64_t     t0 = 0, t1 = 0;
    s_lines = 0, s_tall = false, s_period = MO_TICK_US * 256u, s_asked = 0;
    if (!mo_sync) return;
    for (uint32_t i = 0; s_panel < 0 && ag_dev_enumerate(i, AG_DEV_DISPLAY, &d) == AG_OK; i++) {
        s_panel = ag_dev_open(d.name);
        q.flags = 0, q.line = q.lines = 0;
        if (s_panel >= 0 && (ag_dev_ioctl(s_panel, AG_IOC_DISPLAY_SCAN, &q, sizeof(q)) != AG_OK || !q.lines))
            (void)ag_dev_close(s_panel), s_panel = -1;
    }
    if (s_panel < 0) return;
    int32_t l0 = 0;
    for (int k = 0; k < 40 && !t0; k++, ag_delay(1))
        if (ask(&q, &t0)) l0 = q.line;
        else t0 = 0;
    ag_delay(100);
    for (int k = 0; k < 40 && !t1; k++, ag_delay(1))
        if (!ask(&q, &t1)) t1 = 0;
    if (!t0 || !t1) return;
    /* so many whole refreshes and a part of one between the two */
    const float part = (float)(q.line - l0) / (float)q.lines, took = (float)(t1 - t0);
    const int   whole = mo_floor(took / (float)s_period - part + 0.5f);
    s_period = (uint32_t)(took / ((float)whole + part));
    s_lines = q.lines, s_tall = q.along != 0;
    s_vs = t1 - (uint64_t)s_period * q.line / s_lines;
}

static void leave_panel(void)
{
    if (s_panel < 0) return;
    ag_scan_t q = {0};
    (void)ag_dev_ioctl(s_panel, AG_IOC_DISPLAY_SCAN, &q, sizeof(q));
    (void)ag_dev_close(s_panel);
    s_panel = -1;
}

void mo_light(bool on)
{
    const uint8_t pc = on ? 100 : 0;
    ag_devinfo_t  d;
    /* By the handle there is: closing another, the driver would take it for the end of us. */
    if (s_panel >= 0) (void)ag_dev_ioctl(s_panel, AG_IOC_DISPLAY_BACKLIGHT, (void *)&pc, sizeof(pc));
    else if (ag_dev_enumerate(0, AG_DEV_DISPLAY, &d) == AG_OK) {
        const ag_handle_t h = ag_dev_open(d.name);
        if (h < 0) return;
        (void)ag_dev_ioctl(h, AG_IOC_DISPLAY_BACKLIGHT, (void *)&pc, sizeof(pc));
        (void)ag_dev_close(h);
    }
    if (on) s_fresh = true;
}

/* Has the scan met this piece between two moments?  Counted for mo_stats. */
static bool met(const run_t *r, uint64_t from, uint64_t to)
{
    const int32_t  l0 = s_tall ? r->x0 : r->y0, l1 = s_tall ? r->x1 : r->y1;
    const uint64_t a = s_vs + (uint64_t)s_period * (uint32_t)l0 / s_lines, b = s_vs + (uint64_t)s_period * (uint32_t)l1 / s_lines;
    for (int k = -1; k < 3; k++)
        if (from < b + (int64_t)k * s_period && to > a + (int64_t)k * s_period) return true;
    return false;
}

static bool draw_next(void);
static bool drawn(int i);
static void send_run(int i, const uint16_t *buf)
{
    static uint64_t before; /* the last piece was given to the wire after this */
    const run_t *r = &s_runs[i];
    const int w = r->x1 - r->x0, h = r->y1 - r->y0;
    const ag_blit_t b = {buf, (uint32_t)w * 2, (uint16_t)mo_w, (uint16_t)mo_h, (uint16_t)r->x0, (uint16_t)r->y0,
                         (uint16_t)w, (uint16_t)h};
    if (s_lines) {
        const uint64_t go = s_vs + (uint64_t)s_period * (uint32_t)((s_tall ? r->x1 : r->y1) + MARGIN) / s_lines;
        const uint64_t t = now256();
        if (t < go) mo_stats.wait_us += (uint32_t)((go - t) / 256);
        while (now256() < go) {
            if (!draw_next()) ag_api()->time->delay_us(20);
        }
    }
    /* It would only stand and wait for the wire: a piece can be drawn meanwhile.
     * Where drawing is quick (the S3) that makes the wire wait instead. */
    static uint64_t free_at;
    while (mo_small && !drawn(i + 1) && now256() + 250 * 256 < free_at && draw_next()) { }
    const uint64_t t = now256();
    (void)ag_gfx_present(&b);
    free_at = now256() + (uint64_t)(w * h) * 52; /* 80 MHz; at a slower one it waits, as before */
    if (s_lines) { /* it returns when the one before has gone */
        const uint64_t u = now256();
        if (i && met(r - 1, before, u)) mo_stats.torn++;
        if (i == s_run_n - 1 && met(r, t, u + (uint64_t)(w * h) * 52 + 60 * 256)) mo_stats.torn++;
        before = t;
    }
    if (mo_shadow)
        for (int y = 0; y < h; y++) memcpy(mo_shadow + (r->y0 + y) * mo_w + r->x0, buf + y * w, (size_t)w * 2);
    mo_stats.px += (uint32_t)(w * h);
}

/*
 * Both cores take the next run nobody has, each into one of a few buffers; the
 * frame's thread sends them in order and draws only while the next to go is
 * not ready.  So the wire waits for nobody: with every other run given to each
 * core instead, it stood still whenever the sender was drawing (19 ms for the
 * whole glass against 16).
 *
 * All of this is in internal memory: the S3 has nothing atomic in PSRAM.
 */
#if defined(__XTENSA__)
#define BARRIER() __asm__ __volatile__("memw" ::: "memory")
#elif defined(__riscv)
#define BARRIER() __asm__ __volatile__("fence" ::: "memory")
#else
#define BARRIER() __sync_synchronize()
#endif
#define BUFS 3
typedef struct {
    volatile int32_t next, count, sent; /* the next to draw, how many there are, how many have gone */
    volatile int32_t ready[BUFS];       /* the run in each buffer, plus one */
    volatile uint32_t asleep, quit;
} sync_t;
static sync_t     *sy;
static uint16_t   *s_buf[BUFS]; /* present has copied it when it returns */
/*
 * The rows of gradients, once for the picture: a piece is sixteen pixels wide
 * where the scan goes by columns, and worked out in every piece they were half
 * of all the drawing on the CYD.
 */
#define ROWS 512
static mo_row_t *s_rows;

static ag_sem_t    s_wake;
static ag_thread_t s_helper;

/* Draws one run, if there is one to take. */
static AG_HOT bool draw_next(void)
{
    int32_t i = sy->next;
    if (i >= sy->count || i >= sy->sent + BUFS) return false;
    if (!__atomic_compare_exchange_n(&sy->next, &i, i + 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return true;
    draw_run(i, s_buf[i % BUFS]);
    BARRIER();
    sy->ready[i % BUFS] = i + 1;
    return true;
}

static bool drawn(int i) { return sy->ready[i % BUFS] == i + 1; }

static AG_HOT void helper(void *arg)
{
    (void)arg;
    uint32_t t = mo_now();
    while (!sy->quit) {
        if (draw_next()) { t = mo_now(); continue; }
        if (sy->next < sy->count || mo_now() - t < 300) continue; /* there will be a buffer, or a frame, soon */
        sy->asleep = 1;
        BARRIER();
        if (sy->next >= sy->count && !sy->quit) (void)ag_sem_take(s_wake, 1000);
        sy->asleep = 0;
        t = mo_now();
    }
}

/* From the program's arena; what does not fit there, beside it. */
void *mo_get(size_t n)
{
    void *p = ag_malloc_caps(n, AG_MEM_ZERO);
    return p ? p : ag_malloc_caps(n, AG_MEM_FAST | AG_MEM_ZERO);
}

/*
 * Reading the pictures out of flash costs the S3 a millisecond of a frame that
 * fills the glass, and it has megabytes to keep them in.
 */
static const uint8_t *keep(const uint8_t *far, size_t n)
{
    uint32_t *p = ag_malloc((n + 7) & ~(size_t)3);
    if (!p) return far;
    for (size_t i = 0; i < (n + 3) / 4; i++) p[i] = mo_far_word(far + i * 4);
    return (const uint8_t *)p;
}
void mo_keep_font(mo_font_t *f)
{
    if (mo_small) return;
    const int        n = f->last - f->first + 1;
    const mo_glyph_t g = mo_glyph(f, n - 1);
    f->bits = keep(f->bits, g.at + (size_t)((g.w + 1) >> 1) * g.h);
    f->g = (const mo_glyph_t *)(const void *)keep((const uint8_t *)f->g, (size_t)n * sizeof(*f->g));
}
void mo_keep_mask(mo_mask_t *m)
{
    if (!mo_small) m->bits = keep(m->bits, (size_t)((m->w + 1) >> 1) * m->h);
}

bool mo_open(void)
{
    ag_gfxinfo_t g;
    if (ag_gfx_acquire(&g) != AG_OK) return false;
    mo_w = g.width, mo_h = g.height;
    s_bands = (mo_h + CELL - 1) / CELL;
    if (mo_w > 32 * CELL || s_bands > BANDS || (mo_w & 1)) return false;
    if (!s_list[0]) {
        /* What the board has decides, not which board it is. */
        ag_meminfo_t m;
        ag_meminfo(&m);
        mo_small = m.arena_total < 512 * 1024;
        s_nodes = mo_small ? NODES_SMALL : NODES, s_letters = mo_small ? LETTERS_SMALL : LETTERS;
        const size_t nodes = sizeof(list_t) + (size_t)s_nodes * sizeof(mo_node_t);
        for (int i = 0; i < 2; i++) {
            if (!(s_list[i] = mo_get(nodes + (size_t)s_letters))) return false;
            s_list[i]->text = (char *)s_list[i] + nodes;
        }
        s_hash = mo_get(HASH * 2 + (size_t)s_nodes * 3);
        if (!s_hash) return false;
        if (!mo_small) mo_times = mo_get(MO_TIMES * 2);
        s_was = s_hash + HASH, s_kept = (uint8_t *)(s_was + s_nodes);
    }
    s_piece = mo_small ? mo_w * CELL : 240 * 32;
    const size_t band = (size_t)(s_piece > mo_w * CELL ? s_piece : mo_w * CELL) * 2;
    sy = ag_malloc_caps(sizeof(*sy), AG_MEM_FAST | AG_MEM_ZERO);
    bool ok = sy != NULL;
    for (int i = 0; i < BUFS; i++) ok &= (s_buf[i] = ag_malloc_caps(band, AG_MEM_FAST | AG_MEM_ALIGN32)) != NULL;
    if (!ok) { mo_close(); return false; }
    s_rows = ag_malloc_caps(ROWS * sizeof(*s_rows), AG_MEM_FAST); /* or without */
    s_wake = ag_sem_create(0, 1);
    if (s_wake) s_helper = ag_thread_create(helper, NULL, "glide2", 4096, 5, AG_THREAD_SYS_CORE);
    find_panel();
    s_vs = s_lines ? s_vs : now256();
    s_fresh = true;
    return true;
}

/* Another slot is in front: the panel is left to it, and met anew after. */
void mo_pause(bool on)
{
    leave_panel();
    if (on) return;
    find_panel();
    s_vs = s_lines ? s_vs : now256();
    s_fresh = true;
}

void mo_close(void)
{
    leave_panel();
    if (s_helper) {
        sy->next = 1 << 20;
        sy->quit = 1;
        BARRIER();
        ag_sem_give(s_wake);
        (void)ag_thread_join(s_helper, 2000);
        s_helper = NULL;
    }
    if (s_wake) ag_sem_delete(s_wake), s_wake = NULL;
    for (int i = 0; i < BUFS; i++)
        if (s_buf[i]) ag_free(s_buf[i]), s_buf[i] = NULL;
    if (s_rows) ag_free(s_rows), s_rows = NULL;
    if (sy) ag_free(sy), sy = NULL;
    ag_gfx_release();
}

/*
 * A picture that does not fit in one refresh comes every second one instead:
 * thirty a second evenly is smooth, and sixty and thirty by turns is not.  One
 * that begins with a refresh is overtaken by the scan of the next only after
 * nearly two, so it is whole as well.
 */
static int s_heavy; /* above HEAVY: they do not fit */
#define HEAVY 8
static void weigh(uint32_t us)
{
    if (us * 256u > (mo_small ? s_period : s_period / 4 * 5)) s_heavy += mo_small ? HEAVY : 3;
    else if (s_heavy) s_heavy--;
    if (s_heavy > 2 * HEAVY) s_heavy = 2 * HEAVY;
}

static void paint_rows(void)
{
    list_t *l = s_list[s_cur];
    int     px = 0, used = 0;
    for (int i = 0; i < s_run_n; i++) px += (s_runs[i].x1 - s_runs[i].x0) * (s_runs[i].y1 - s_runs[i].y0);
    if (!s_rows || px < mo_w * mo_h / 6) return;
    for (int i = 0; i < l->count; i++) {
        mo_node_t *n = &l->n[i];
        const int  h = n->by1 - n->by0;
        if (n->kind != MO_BOX || n->rgb == n->rgb2 || used + h > ROWS || n->bx1 - n->bx0 < 32) continue;
        mo_paint_rows(n, s_rows + used);
        n->rows = s_rows + used, used += h;
    }
}

bool mo_end(void)
{
    mo_stats_t *st = &mo_stats;
    const uint32_t t0 = mo_now();
    differ();
    find_runs();
    const uint32_t t1 = mo_now();
    if (st->reset) memset(st, 0, sizeof(*st));
    st->build_us += t1 - t0;
    st->ticks += (uint32_t)s_steps;
    if (!s_run_n) return false;
    paint_rows();

    const uint32_t w0 = st->wait_us;

    /* Closed while it changes: a helper still looking must not take an old number. */
    sy->next = 1 << 20;
    BARRIER();
    sy->sent = 0;
    for (int i = 0; i < BUFS; i++) sy->ready[i] = 0;
    sy->count = s_run_n;
    BARRIER();
    sy->next = 0;
    BARRIER();
    if (s_helper && mo_two_cores && s_run_n > 1 && sy->asleep) ag_sem_give(s_wake);
    for (int i = 0; i < s_run_n; i++) {
        const uint32_t a = mo_now();
        while (sy->ready[i % BUFS] != i + 1) (void)draw_next();
        BARRIER();
        const uint32_t b = mo_now();
        send_run(i, s_buf[i % BUFS]);
        BARRIER();
        sy->sent = i + 1;
        st->draw_us += b - a, st->send_us += mo_now() - b;
    }
    const uint32_t us = mo_now() - t0 - (st->wait_us - w0); /* waiting for the scan is not work */
    weigh(us);
    st->last_us = (uint16_t)(us > 65535 ? 65535 : us);
    if (mo_times && st->drawn < MO_TIMES) mo_times[st->drawn] = st->last_us;
    st->drawn++, st->runs += (uint32_t)s_run_n;
    return true;
}

void mo_wait(bool idle)
{
    follow();
    uint64_t now = now256();
    uint32_t gone = now > s_vs ? (uint32_t)((now - s_vs) / s_period) : 0;
    /* Too far into this one, and the scan would come round again before the
     * writing is over: then the next, whole, rather than this one torn.
     * What begins to move after a rest begins with all of its time. */
    const bool     heavy = !idle && s_heavy > HEAVY;
    const uint32_t least = heavy ? 2 : 1;
    const bool late = gone && s_lines && (now - s_vs) % s_period > (uint64_t)s_period * (idle || heavy || mo_small ? 2 : 6) / 10;
    if (gone < least || late) {
        if (gone + 1 < least) gone = least - 1;
        const uint64_t t = s_vs + (uint64_t)(gone + 1) * s_period;
        while ((now = now256()) < t) {
            const uint32_t left = (uint32_t)((t - now) / 256);
            if (left > 1300) ag_delay((left - 300) / 1000);
        }
        gone++;
    }
    if (!idle && gone > 1) mo_stats.skipped += gone - 1;
    if (!idle && gone > 2) mo_stats.slow++;
    s_steps = idle ? 1 : gone > 4 ? 4 : (int)gone;
    s_vs += (uint64_t)gone * s_period;
}

uint32_t mo_period(void) { return s_period / 256; }
uint32_t mo_beat(void) { return (uint32_t)(s_vs / 256); }
