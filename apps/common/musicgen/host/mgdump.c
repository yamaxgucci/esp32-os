/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Prints a piece as text, for host/compare.mjs.
 *   mgdump style sub seed bars intensity valence tension free real
 *   mgdump style sub seed bars i v t free real  style2 sub2 seed2 [seconds]
 * The second form crosses over into another piece after `bars`, and plays
 * eight bars of it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../mg.h"
#include "../mg_bridge.h"
#include "../mg_sing.h"
static mg_sing *g; /* VOX=file: lo-fi is sung, and a note says which syllable */
#ifdef MGDUMP_STUB
int   mg_va_note(int s) { (void)s; return 0; }
float mg_va_rev(int s) { (void)s; return 0; }
float mg_va_dly(int s) { (void)s; return 0; }
#endif
static mg_comp   c, d, w;
static mg_bridge br;
static mg_ev     a[MG_MAXEV], b[MG_MAXEV], a2[MG_MAXEV], b2[MG_MAXEV];
static int       mx;

static void start(mg_comp *x, char **v, int fr, int real, mg_ev *p, mg_ev *q)
{
    int st = 0, sub = 0;
    while (strcmp(mg_styles[st].id, v[0])) st++;
    while (strcmp(mg_styles[st].subs[sub], v[1])) sub++;
    mg_comp_init(x, st, sub, v[2], fr, p, q);
    x->opt_real = (uint8_t)real;
    if (g && st == MG_LOFI) mg_sing_dress(g, x);
}
static void show(const mg_comp *x, const char *what, int i)
{
    printf("%s %d %.6f %s", what, i, x->bpm_out, x->ch[0].sym);
    if (x->nch > 1) printf(",%s", x->ch[1].sym);
    printf(" %d\n", x->lastmode);
    if (x->ev.n > mx) mx = x->ev.n;
    for (int k = 0; k < x->ev.n; k++) {
        const mg_ev *e = mg_at(x, k);
        if (e->type == MG_NOTE) printf("n %s %.5f %.5f %d %d %d\n", x->tr[e->tr].id, e->t, e->d, e->p, e->v, (e->fl & (3 | MG_HIDE)) + (x->sing && e->tr == x->singer ? 1000 + (int)e->gl : 0));
        else printf("%s %s %.5f %d %.4f\n", e->type == MG_CC ? "c" : "p", x->tr[e->tr].id, e->t, e->v, e->a);
    }
}
static void out(void *ctx, mg_bridge *q, int isnew, int i, int of)
{
    (void)ctx; (void)of;
    show(q->c[isnew], isnew ? "N" : "O", q->u * 10 + i);
    printf("k %d", q->c[isnew]->keyout);
    for (int t = 0; t < q->c[isnew]->ntr; t++) printf(" %.4f %.4f", q->la[t], q->lb[t]);
    for (int k = 0; k < q->ncut; k++) printf(" %.4f %d", q->cutt[k], q->cut[k]);
    printf(" %d %d\n", q->pit, q->hang);
}
int main(int n, char **v)
{
    if (n < 10) return 1;
    if (getenv("VOX")) {
        static uint8_t f[1 << 20]; static int16_t ring[MG_RATE];
        FILE *h = fopen(getenv("VOX"), "rb");
        g = malloc(mg_sing_size());
        if (!h || !mg_sing_init(g, f, (uint32_t)fread(f, 1, sizeof f, h), ring, MG_RATE)) return 1;
    }
    mg_params p = { atof(v[5]), atof(v[6]), atof(v[7]), 1, 1, 0 };
    const int bars = atoi(v[4]);
    uint32_t  used = 0;
    start(&c, v + 1, atoi(v[8]), atoi(v[9]), a, b);
    for (int i = 0; i < bars; i++) {
        p.soft = i % 16 > 11;
        mg_next(&c, &p);
        show(&c, "B", i);
        if (i >= bars - 4) for (int k = 0; k < c.ev.n; k++) if (mg_at(&c, k)->type == MG_NOTE) used |= 1u << mg_at(&c, k)->tr;
    }
    if (n > 12) {
        p.soft = 0;
        start(&d, v + 10, atoi(v[8]), atoi(v[9]), a2, b2);
        mg_bridge_init(&br, &c, &d, n > 13 ? atof(v[13]) : 8, &p, used, &w);
        while (!mg_bridge_next(&br, &p, out, 0)) ;
        for (int i = 0; i < 8; i++) { mg_next(&d, &p); show(&d, "B", i); }
    }
    fprintf(stderr, "max events %d, composer %u bytes, bridge %u\n", mx, (unsigned)sizeof c, (unsigned)sizeof br);
    return 0;
}
