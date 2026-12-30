/*
 * The recordings of the blow, a few bits a sample: a predictor of eight taps
 * for the whole recording, a step for every 64 samples, and a search over
 * several histories at once for the codes that leave the least noise where the
 * recording itself is quiet.  Called from pack.py as a library.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <math.h>
#include <stdint.h>
#include <string.h>
#define M 16
#define B 64
typedef struct { float h[8], ew[8], ef[8]; double cost; uint8_t code[B]; } path;

static double run(const path *from, int nf, const float *x, int n, const float *a, const float *g, int bits, float q, path *to, int *nt)
{
    /* error weighted by A(z) / A(z/g) */
    static path p[2][M * 3 + M];
    int          k = nf, cur = 0;
    const int    lv = 1 << bits;
    memcpy(p[0], from, sizeof *from * (size_t)nf);
    for (int i = 0; i < n; i++) {
        path *s = p[cur], *d = p[!cur];
        struct { double c; int f, code; float y, e, w; } c[M * 3];
        int m = 0;
        for (int j = 0; j < k; j++) {
            float pr = 0, wb = 0;
            for (int t = 0; t < 8; t++) { pr += a[t] * s[j].h[t]; wb += -a[t] * s[j].ew[t] + a[t] * g[t] * s[j].ef[t]; }
            const float u = (x[i] - pr) / q + (float)(lv - 1) * .5f;
            int         b = (int)lrintf(u);
            for (int o = -1; o <= 1; o++) {
                int v = b + o;
                if (v < 0 || v >= lv) { if (o) continue; v = v < 0 ? 0 : lv - 1; }
                const float y = pr + ((float)v - (float)(lv - 1) * .5f) * q, e = x[i] - y, w = e + wb;
                c[m].c = s[j].cost + (double)w * w; c[m].f = j; c[m].code = v; c[m].y = y; c[m].e = e; c[m].w = w; m++;
            }
        }
        int nk = 0;
        while (nk < M && nk < m) {
            int best = -1;
            for (int j = 0; j < m; j++) if (c[j].c >= 0 && (best < 0 || c[j].c < c[best].c)) best = j;
            if (best < 0) break;
            path *o = &d[nk++]; const path *f = &s[c[best].f];
            for (int t = 7; t > 0; t--) { o->h[t] = f->h[t - 1]; o->ew[t] = f->ew[t - 1]; o->ef[t] = f->ef[t - 1]; }
            o->h[0] = c[best].y; o->ew[0] = c[best].e; o->ef[0] = c[best].w; o->cost = c[best].c;
            memcpy(o->code, f->code, (size_t)i); o->code[i] = (uint8_t)c[best].code;
            c[best].c = -1;
        }
        k = nk; cur = !cur;
    }
    memcpy(to, p[cur], sizeof *to * (size_t)k); *nt = k;
    return to[0].cost;
}
/* y[n] and code[n], step[n / 64]; gain: the smallest step */
__declspec(dllexport) void pno_enc(const float *x, int n, const float *a, float gamma, int bits, float gain, uint8_t *code, uint8_t *step, float *y)
{
    static path now[M], best[M], t[M];
    float       g[8], f = 1;
    int         k = 1, idx = 8;
    for (int i = 0; i < 8; i++) { f *= gamma; g[i] = f; }
    memset(now, 0, sizeof now);
    for (int b = 0; b * B < n; b++) {
        double c = -1; int bk = 0, bi = 0, nk;
        for (int s = 0; s < 16; s++) {
            if (b && (s < idx - 5 || s > idx + 5)) continue;
            const double v = run(now, k, x + b * B, B, a, g, bits, gain * powf(2, (float)s / 2), t, &nk);
            if (c < 0 || v < c) { c = v; bk = nk; bi = s; memcpy(best, t, sizeof t); }
        }
        idx = bi; step[b] = (uint8_t)bi; k = bk; memcpy(now, best, sizeof now);
        /* one history from here on: it costs little at 64 samples */
        memcpy(code + b * B, now[0].code, B); k = 1; now[0].cost = 0;
    }
    float h[8] = { 0 };
    for (int i = 0; i < n; i++) {
        float pr = 0;
        for (int t2 = 0; t2 < 8; t2++) pr += a[t2] * h[t2];
        pr += ((float)code[i] - (float)((1 << bits) - 1) * .5f) * gain * powf(2, (float)step[i / B] / 2);
        for (int t2 = 7; t2 > 0; t2--) h[t2] = h[t2 - 1];
        y[i] = h[0] = pr;
    }
}
