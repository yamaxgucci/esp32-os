/*
 * MUSICGEN - one block of a preset of the big synthesizer (k_va).  It is apart
 * from mg_synth.c for the sake of the 32 KB of fast memory: its loops are the
 * small functions there, and what is here runs once a block.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "mg_synth_i.h"

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

void mgi_va_block(mg_synth *s, voice *v, float k, float cc, float *o)
{
    const mg_va *p = v->va;
    const float  t = v->age;
    int          i, u;
    k += p->fine * .01f + p->vd * .01f * mgf_sin1(p->vr * t + v->sl[0]) * minf(1, t * 1.5f);
    if (p->pe != 0) k += p->pe * mgf_exp(-3 * t * mgf_rcp(p->pt));
    if (!v->st) { v->fe += DT * mgf_rcp(p->fa); if (v->fe >= 1) { v->fe = 1; v->st = 1; } }
    else v->fe = p->fs + (v->fe - p->fs) * mgf_exp(-3 * DT * mgf_rcp(p->fd));
    v->jc -= DT * p->jr;
    if (v->jc <= 0) { v->jc += .5f + rnd01(s); v->jt = rnd(s); }
    v->j += (v->jt - v->j) * minf(1, DT * p->jr * 5);
    const float f0 = 440.0f / MG_RATE * mgf_exp2((k - 69) * (1.0f / 12));
    const float amp = (1 - p->td * (.5f + .5f * mgf_sin1(p->tr * t + v->sl[1]))) * (1 - p->jd * (.5f + .5f * v->j));
    const float g1 = mgf_sqrt(1 - p->mix), g2 = mgf_sqrt(p->mix), f2 = f0 * mgf_exp2(p->semi * (1.0f / 12)), f3 = f0 * mgf_exp2(p->semi3 * (1.0f / 12));
    const int   n = s->uni;
    /* three voices of a unison add up to .94; fewer are louder each */
    const float q = n == 3 ? .54f : n == 2 ? .665f : .94f;
    const float osc = v->npar ? mgf_sqrt(1 - p->md) : 1;
    for (i = 0; i < B; i++) o[i] = 0;
    for (u = 0; u < n; u++) {
        const float w = n == 3 ? (float)(u - 1) : n == 2 ? (u ? .8f : -.8f) : 0;
        const float dr = p->drift * (mgf_sin1(t * (.0493f + u * .0271f) + v->sl[2] + u * .318f) + mgf_sin1(t * (.132f + u * .0175f) + v->sl[3])) * .5f;
        const float c = mgf_exp2((w * p->det + dr) * (1.0f / 1200));
        const float d1 = minf(.45f, f0 * c), d2 = minf(.45f, f2 * mgf_exp2((-w * p->det * .8f - dr * .7f) * (1.0f / 1200))), d3 = minf(.45f, f3 * mgf_exp2((w * p->det * .6f - dr * .5f) * (1.0f / 1200)));
        float a = v->p1[u], m = v->pm[u];
        const float ga = g1 * q * osc, gb = g2 * q * osc;
        if (p->fm <= .01f) a = mgi_add_osc(s->sn, o, a, d1, p->w1, ga * (1 - p->ring));
        else {
            const float u1 = minf(1, p->w1) * ga * (1 - p->ring), t1 = ga * (1 - p->ring) - u1, fd = p->fm * (1 / PI2);
            float dm = f0 * p->fmr * c;
            dm -= (float)(int)dm;
            mgi_fm_osc(s->sn, o, &a, &m, d1, dm, fd, t1, u1);
        }
        if (p->ring > .004f) { /* the product of the two, as plain sines */
            const float b = v->p2[u], x = v->p1[u];
            const float g = 1.1f * p->ring * q * osc;
            const float *sn = s->sn;
            uint32_t     y = FIX(b), z = FIX(x);
            const uint32_t dy = FIX(d2), dz = FIX(d1);
            for (i = 0; i < B; i++) { y += dy; z += dz; o[i] += SINE(z) * SINE(y) * g; }
            v->p2[u] = mgi_add_osc(s->sn, o, v->p2[u], d2, p->w2, gb * (1 - p->ring));
        } else if (p->mix > .004f) v->p2[u] = mgi_add_osc(s->sn, o, v->p2[u], d2, p->w2, gb);
        /* the third is quiet and high: one copy, not a unison of it */
        if (u == 0 && p->mix3 > .004f) v->p3[u] = mgi_add_osc(s->sn, o, v->p3[u], d3, p->w2, p->mix3 * .94f * osc);
        v->p1[u] = a; v->pm[u] = m;
    }
    if (p->sub > .004f) v->ps = mgi_add_osc(s->sn, o, v->ps, f0 * .5f, 0, p->sub * 1.3f);
    if (p->noise > .002f) { const float g = p->noise * p->noise * 2.4f * mgf_sqrt(1 - p->wide * (2 - p->wide) * .5f); mgi_hiss(s, o, g); }

    /* high-pass, then four poles with resonance */
    const float kh = 1 - mgf_exp(-PI2 * PER * p->hp), drv = 1 + p->drv * 5, og = mgf_rcp(1 + p->drv * 1.6f);
    const float fc = maxf(30, minf(MG_RATE * .42f, p->cut * mgf_exp2(p->fenv * v->fe + p->cd * mgf_sin1(p->cr * t + v->sl[4]) * .5f + (k - 60) * .025f + cc * 2.4f)));
    const float g = 1 - mgf_exp(-PI2 * PER * fc), K = p->res * 3.9f, mg = (1 + K * .45f) * og;
    mgi_ladder(o, &v->z1, kh, g, K, drv * .5f, mg * 2);

    if (p->fg > .004f) { /* three formants creeping between two places */
        const float mv = mgf_sin1(p->fmr2 * t + v->sl[5]) * p->fmv * .5f, iq = mgf_rcp(p->fq), dry = 1 - p->fg;
        float wf[3], gg[3];
        for (int j = 0; j < 3; j++) {
            const float f = j == 0 ? p->f1 : j == 1 ? p->f2 : p->f3, m = j == 0 ? 1 : j == 1 ? -.8f : .5f;
            wf[j] = mgf_tan(3.1415927f * PER * minf(MG_RATE * .4f, f * mgf_exp2(mv * m)));
            gg[j] = iq * (j == 0 ? 1 : j == 1 ? .75f : .5f) * 2.6f * p->fg;
        }
        float in[B];
        for (i = 0; i < B; i++) { in[i] = o[i]; o[i] *= dry; }
        for (int j = 0; j < 3; j++) mgi_formant(o, in, &v->b[2 * j], wf[j], iq, gg[j]);
    }
    if (v->npar) { /* tones that ring out each on its own */
        const float oe = t < p->a ? 1 : p->s + (1 - p->s) * mgf_exp(-3 * (t - p->a) * mgf_rcp(p->d)), st = (oe - v->oe) / B;
        float e = v->oe;
        for (i = 0; i < B; i++) { e += st; o[i] *= e; }
        v->oe = oe;
        float *pa[3], da[3], ga[3], gs[3];
        int    m = 0;
        for (int j = 0; j < v->npar; j++) {
            const float f = f0 * p->par[j][0], ga0 = v->ml[j];
            v->ml[j] = ga0 * v->mk[j];
            if (f > .44f || ga0 < 1e-4f) continue;
            pa[m] = &v->mc[j]; da[m] = f; ga[m] = ga0; gs[m] = (v->ml[j] - ga0) / B;
            if (++m == 3) { mgi_tones(s->sn, o, pa, da, ga, gs); m = 0; }
        }
        while (m--) mgi_tone(s->sn, o, pa[m], da[m], ga[m], gs[m]);
    }
    const float a0 = v->am < 0 ? amp : v->am, st = (amp - a0) / B;
    float a = a0;
    for (i = 0; i < B; i++) { a += st; o[i] *= a; }
    v->am = amp;
}

#ifdef MG_WIDE
/* The same with two sides, as the browser version has it: the voices of the
 * unison stand apart, and each side has filters of its own.  Twice the work,
 * so it is for machines that have it to spare. */
void mgi_va_wide(mg_synth *s, voice *v, float k, float cc, float *L, float *R)
{
    const mg_va *p = v->va;
    const float  t = v->age;
    float        x[B], y[B];
    int          i, u;
    k += p->fine * .01f + p->vd * .01f * mgf_sin1(p->vr * t + v->sl[0]) * minf(1, t * 1.5f);
    if (p->pe != 0) k += p->pe * mgf_exp(-3 * t * mgf_rcp(p->pt));
    if (!v->st) { v->fe += DT * mgf_rcp(p->fa); if (v->fe >= 1) { v->fe = 1; v->st = 1; } }
    else v->fe = p->fs + (v->fe - p->fs) * mgf_exp(-3 * DT * mgf_rcp(p->fd));
    v->jc -= DT * p->jr;
    if (v->jc <= 0) { v->jc += .5f + rnd01(s); v->jt = rnd(s); }
    v->j += (v->jt - v->j) * minf(1, DT * p->jr * 5);
    const float f0 = 440.0f / MG_RATE * mgf_exp2((k - 69) * (1.0f / 12));
    const float amp = (1 - p->td * (.5f + .5f * mgf_sin1(p->tr * t + v->sl[1]))) * (1 - p->jd * (.5f + .5f * v->j));
    const float g1 = mgf_sqrt(1 - p->mix), g2 = mgf_sqrt(p->mix), f2 = f0 * mgf_exp2(p->semi * (1.0f / 12)), f3 = f0 * mgf_exp2(p->semi3 * (1.0f / 12));
    const float osc = v->npar ? mgf_sqrt(1 - p->md) : 1, plain = 1 - p->ring;
    for (i = 0; i < B; i++) L[i] = R[i] = 0;
    for (u = 0; u < 3; u++) {
        const float w = (float)(u - 1), dr = p->drift * (mgf_sin1(t * (.0493f + u * .0271f) + v->sl[2] + u * .318f) + mgf_sin1(t * (.132f + u * .0175f) + v->sl[3])) * .5f;
        const float c = mgf_exp2((w * p->det + dr) * (1.0f / 1200)), d1 = minf(.45f, f0 * c), d2 = minf(.45f, f2 * mgf_exp2((-w * p->det * .8f - dr * .7f) * (1.0f / 1200)));
        const float a0 = v->p1[u], b0 = v->p2[u];
        for (i = 0; i < B; i++) x[i] = 0;
        if (p->fm <= .01f) v->p1[u] = mgi_add_osc(s->sn, x, a0, d1, p->w1, g1 * plain);
        else {
            const float u1 = minf(1, p->w1) * g1 * plain;
            float dm = f0 * p->fmr * c;
            dm -= (float)(int)dm;
            mgi_fm_osc(s->sn, x, &v->p1[u], &v->pm[u], d1, dm, p->fm * (1 / PI2), g1 * plain - u1, u1);
        }
        if (p->mix > .004f || p->ring > .004f) v->p2[u] = mgi_add_osc(s->sn, x, b0, d2, p->w2, g2 * plain);
        if (p->ring > .004f) { /* one wave times the other */
            float a[B] = { 0 }, b[B] = { 0 };
            (void)mgi_add_osc(s->sn, a, a0, d1, p->w1, 1); (void)mgi_add_osc(s->sn, b, b0, d2, p->w2, 1);
            for (i = 0; i < B; i++) x[i] += a[i] * b[i] * 1.6f * p->ring;
        }
        if (p->mix3 > .004f) v->p3[u] = mgi_add_osc(s->sn, x, v->p3[u], minf(.45f, f3 * mgf_exp2((w * p->det * .6f - dr * .5f) * (1.0f / 1200))), p->w2, p->mix3);
        const float q = (u == 1 ? .62f : .5f) * osc, pl = q * (1 - w * p->wide), pr = q * (1 + w * p->wide);
        for (i = 0; i < B; i++) { L[i] += x[i] * pl; R[i] += x[i] * pr; }
    }
    if (p->sub > .004f) { for (i = 0; i < B; i++) x[i] = 0; v->ps = mgi_add_osc(s->sn, x, v->ps, f0 * .5f, 0, p->sub * 1.3f); for (i = 0; i < B; i++) { L[i] += x[i]; R[i] += x[i]; } }
    if (p->noise > .002f) {
        const float g = p->noise * p->noise * 2.4f;
        for (i = 0; i < B; i++) x[i] = y[i] = 0;
        mgi_hiss(s, x, g); mgi_hiss(s, y, g);
        for (i = 0; i < B; i++) { L[i] += x[i]; R[i] += y[i] * p->wide + x[i] * (1 - p->wide); }
    }
    const float kh = 1 - mgf_exp(-PI2 * PER * p->hp), drv = 1 + p->drv * 5, og = mgf_rcp(1 + p->drv * 1.6f);
    const float fc = maxf(30, minf(MG_RATE * .42f, p->cut * mgf_exp2(p->fenv * v->fe + p->cd * mgf_sin1(p->cr * t + v->sl[4]) * .5f + (k - 60) * .025f + cc * 2.4f)));
    const float g = 1 - mgf_exp(-PI2 * PER * fc), K = p->res * 3.9f, mg = (1 + K * .45f) * og;
    mgi_ladder(L, &v->z1, kh, g, K, drv * .5f, mg * 2);
    mgi_ladder(R, v->side, kh, g, K, drv * .5f, mg * 2);
    if (p->fg > .004f) {
        const float mv = mgf_sin1(p->fmr2 * t + v->sl[5]) * p->fmv * .5f, iq = mgf_rcp(p->fq), dry = 1 - p->fg;
        for (i = 0; i < B; i++) { x[i] = L[i]; y[i] = R[i]; L[i] *= dry; R[i] *= dry; }
        for (int j = 0; j < 3; j++) {
            const float f = j == 0 ? p->f1 : j == 1 ? p->f2 : p->f3, m = j == 0 ? 1 : j == 1 ? -.8f : .5f;
            const float wf = mgf_tan(3.1415927f * PER * minf(MG_RATE * .4f, f * mgf_exp2(mv * m))), gg = iq * (j == 0 ? 1 : j == 1 ? .75f : .5f) * 2.6f * p->fg;
            mgi_formant(L, x, &v->b[2 * j], wf, iq, gg); mgi_formant(R, y, &v->side[5 + 2 * j], wf, iq, gg);
        }
    }
    if (v->npar) {
        const float oe = t < p->a ? 1 : p->s + (1 - p->s) * mgf_exp(-3 * (t - p->a) * mgf_rcp(p->d)), st = (oe - v->oe) / B;
        float e = v->oe;
        for (i = 0; i < B; i++) { e += st; L[i] *= e; R[i] *= e; }
        v->oe = oe;
        for (int j = 0; j < v->npar; j++) {
            const float f = f0 * p->par[j][0], ga = v->ml[j], pn = j ? (j & 1 ? .5f : -.5f) * p->wide : 0;
            v->ml[j] = ga * v->mk[j];
            if (f > .44f || ga < 2e-5f) continue;
            const float gs = (v->ml[j] - ga) / B;
            float a = v->mc[j];
            mgi_tone(s->sn, L, &a, f, ga * (1 - pn), gs * (1 - pn));
            mgi_tone(s->sn, R, &v->mc[j], f, ga * (1 + pn), gs * (1 + pn));
        }
    }
    const float a0 = v->am < 0 ? amp : v->am, st = (amp - a0) / B;
    float a = a0;
    for (i = 0; i < B; i++) { a += st; L[i] *= a; R[i] *= a; }
    v->am = amp;
}
#endif
