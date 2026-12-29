/*
 * QUILT's engine - the song itself and what is done to it.  See dw.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include "dw_math.h"
#include <string.h>

#define VA (1 << DK_VA)
#define SY (1 << DK_VA | 1 << DK_PCM)
#define SO (1 << DK_VA | 1 << DK_PCM | 1 << DK_AUDIO)
#define EV 15

const dw_pinfo dw_pinfos[] = {
    { DP_VOL, EV, 96, 127, 0, "Громкость", "Volume", 0 },
    { DP_PAN, EV, 64, 127, 1, "Панорама", "Pan", 0 },
    { DP_DLY, SO, 0, 127, 0, "Эхо", "Echo", 0 },
    { DP_REV, SO, 0, 127, 0, "Зал", "Room", 0 },
    { DP_FX, SO, 0, DF_N - 1, 0, "Эффект", "Effect", "нет|дрож. края|цифра|хорус|тембр|сжатие|нарезка|качка" },
    { DP_FXA, SO, 64, 127, 0, "Сила", "Amount", 0 },
    { DP_FXB, SO, 64, 127, 0, "Оттенок", "Colour", 0 },
    { DP_W1, VA, 0, 4, 0, "Волна 1", "Wave 1", "пила|импульс|треуг.|синус|3 пилы" },
    { DP_OCT, SY, 2, 4, 0, "Октава", "Octave", "-2|-1|0|+1|+2" },
    { DP_PW, VA, 64, 127, 0, "Ширина", "Width", 0 },
    { DP_W2, VA, 0, 3, 0, "Волна 2", "Wave 2", "пила|импульс|треуг.|синус" },
    { DP_SEMI, SY, 24, 48, 1, "Полутоны", "Semitones", "" },
    { DP_FINE, SY, 70, 127, 1, "Расстройка", "Detune", 0 },
    { DP_MIX, VA, 40, 127, 0, "1 - 2", "1 - 2", 0 },
    { DP_SUB, VA, 0, 127, 0, "Саб", "Sub", 0 },
    { DP_NOISE, VA, 0, 127, 0, "Шум", "Noise", 0 },
    { DP_FTYPE, SY, 0, 3, 0, "Фильтр", "Filter", "НЧ 24|НЧ 12|полоса|ВЧ" },
    { DP_CUT, SY, 90, 127, 0, "Срез", "Cutoff", 0 },
    { DP_RES, SY, 20, 127, 0, "Резонанс", "Resonance", 0 },
    { DP_FENV, SY, 80, 127, 1, "Ог. среза", "Env to cut", 0 },
    { DP_KEYT, SY, 40, 127, 0, "По клавише", "Key track", 0 },
    { DP_DRV, SY, 0, 127, 0, "Перегруз", "Drive", 0 },
    { DP_FA, SY, 0, 127, 0, "Ф атака", "F attack", 0 },
    { DP_FD, SY, 70, 127, 0, "Ф спад", "F decay", 0 },
    { DP_FS, SY, 30, 127, 0, "Ф уровень", "F sustain", 0 },
    { DP_FR, SY, 60, 127, 0, "Ф конец", "F release", 0 },
    { DP_AA, SY, 5, 127, 0, "Атака", "Attack", 0 },
    { DP_AD, SY, 70, 127, 0, "Спад", "Decay", 0 },
    { DP_AS, SY, 100, 127, 0, "Уровень", "Sustain", 0 },
    { DP_AR, SY, 50, 127, 0, "Конец", "Release", 0 },
    { DP_LRATE, SY, 60, 127, 0, "LFO темп", "LFO rate", 0 },
    { DP_LWAVE, SY, 0, 3, 0, "LFO волна", "LFO wave", "треуг.|пила|квадрат|случай" },
    { DP_LPIT, SY, 0, 127, 0, "LFO - тон", "LFO - pitch", 0 },
    { DP_LCUT, SY, 0, 127, 0, "LFO - срез", "LFO - cut", 0 },
    { DP_LPW, VA, 0, 127, 0, "LFO - шир.", "LFO - width", 0 },
    { DP_GLIDE, SY, 0, 127, 0, "Скольжение", "Glide", 0 },
    { DP_MODE, SY, 0, 2, 0, "Голоса", "Voices", "много|один|легато" },
    { DP_VELA, SY, 80, 127, 0, "Сила - гр.", "Vel - loud", 0 },
    { DP_VELF, SY, 30, 127, 0, "Сила - срез", "Vel - cut", 0 },
};
const int dw_npinfos = (int)(sizeof dw_pinfos / sizeof dw_pinfos[0]);

const dw_pinfo dw_ginfos[DG_N] = {
    { DG_VOL, EV, 100, 127, 0, "Громкость", "Volume", 0 },
    { DG_DTIME, EV, 3, 7, 0, "Время эха", "Echo time", "1/16|1/8 т|1/8|1/8 .|1/4 т|1/4|1/4 .|1/2" },
    { DG_DFB, EV, 50, 127, 0, "Повторы", "Repeats", 0 },
    { DG_DTONE, EV, 80, 127, 0, "Яркость эха", "Echo tone", 0 },
    { DG_RSIZE, EV, 80, 127, 0, "Размер зала", "Room size", 0 },
    { DG_RDAMP, EV, 60, 127, 0, "Глушение", "Damping", 0 },
    { DG_PUSH, EV, 0, 127, 0, "Плотность", "Push", 0 },
    { DG_CLICK, EV, 0, 127, 0, "Метроном", "Metronome", 0 },
};

const dw_pinfo *dw_pinfo_of(int kind, int id)
{
    for (int i = 0; i < dw_npinfos; i++) if (dw_pinfos[i].id == id && dw_pinfos[i].kinds >> kind & 1) return &dw_pinfos[i];
    return NULL;
}

/* ---- a new one ------------------------------------------------------------- */

static void put_name(char *to, size_t n, const char *s)
{
    size_t i = 0;
    for (; s[i] && i + 1 < n; i++) to[i] = s[i];
    while (i > 0 && s[i] && ((uint8_t)s[i] & 0xC0) == 0x80) i--; /* not in the middle of a letter */
    to[i] = 0;
}
void dw_track_init(dw_song *s, int t, int kind)
{
    static const char *const k[DK_KINDS] = { "ANALOG", "SAMPLE", "AUDIO", "MIDI" };
    dw_track *r = &s->tr[t];
    memset(r, 0, sizeof *r);
    r->kind = (uint8_t)kind;
    r->preset = 255;
    for (int i = 0; i < dw_npinfos; i++) if (dw_pinfos[i].kinds >> kind & 1) r->p[dw_pinfos[i].id] = dw_pinfos[i].def;
    put_name(r->name, sizeof r->name, k[kind]);
    r->prog = 255;
    if (kind == DK_PCM) memcpy(r->inst, "*0", 3);
    if (kind == DK_MIDI) {
        static const uint8_t cc[DP_KNOBS] = { 74, 71, 1, 16, 17, 18, 19, 73 };
        for (int i = 0; i < DP_KNOBS; i++) { r->p[DP_CCV + i] = 255; r->p[DP_CCN + i] = cc[i]; }
        r->p[DP_VOL] = 100;
    }
}
void dw_song_new(dw_song *s)
{
    memset(s, 0, sizeof *s);
    put_name(s->name, sizeof s->name, "NEW");
    s->tempo = 1200;
    s->num = s->den = 4;
    s->loop = 1;
    s->ntr = DW_TRACKS < 4 ? DW_TRACKS : 4;
    s->nsc = 4;
    for (int i = 0; i < DG_N; i++) s->g[i] = dw_ginfos[i].def;
    memset(s->cell, DW_NONE, sizeof s->cell);
    for (int i = 0; i < DW_SCENES; i++) s->sc[i].rep = 1;
    for (int t = 0; t < DW_TRACKS; t++) dw_track_init(s, t, t == 1 ? DK_PCM : t == 2 ? DK_AUDIO : t == 3 ? DK_MIDI : DK_VA);
    for (int i = 0; i < DW_CLIPS; i++) memset(s->clip[i].lane_of, DW_NONE, DW_LANES);
}

/* ---- how long ----------------------------------------------------------------- */

int dw_bar(const dw_song *s) { return DW_PPQ * 4 * s->num / (s->den ? s->den : 4); }
int dw_scene_empty(const dw_song *s, int sc)
{
    for (int t = 0; t < s->ntr; t++) if (s->cell[sc][t] < DW_CLIPS) return 0;
    return s->sc[sc].bars == 0;
}
int dw_scene_len(const dw_song *s, int sc)
{
    const int bar = dw_bar(s);
    int       n = 0;
    if (s->sc[sc].bars) return s->sc[sc].bars * bar;
    for (int t = 0; t < s->ntr; t++) if (s->cell[sc][t] < DW_CLIPS) { const int k = s->clip[s->cell[sc][t]].len; if (k > n) n = k; }
    return n <= bar ? bar : (n + bar - 1) / bar * bar;
}

/* ---- clips ----------------------------------------------------------------------- */

/* in turn, so that a deleted one stays whole for as long as it can: the way back needs it */
int dw_clip_next(const dw_song *s)
{
    for (int i = 0; i < DW_CLIPS; i++) { const int k = (s->turn + i) % DW_CLIPS; if (!s->clip[k].used) return k; }
    return -1;
}
int dw_clip_new(dw_song *s, int sc, int t, int len)
{
    int k = s->cell[sc][t];
    if (k >= DW_CLIPS) { if ((k = dw_clip_next(s)) < 0) return -1; s->turn = (uint8_t)((k + 1) % DW_CLIPS); }
    dw_clip *c = &s->clip[k];
    c->n = 0; c->nreg = 0;
    c->len = (uint16_t)dw_clampi(len, DW_STEP, DW_MAXLEN);
    memset(c->lane_of, DW_NONE, sizeof c->lane_of);
    memset(c->lane, DW_HOLD, sizeof c->lane);
    c->used = 1;
    s->cell[sc][t] = (uint8_t)k;
    return k;
}
void dw_clip_kill(dw_song *s, int sc, int t)
{
    const int k = s->cell[sc][t];
    s->cell[sc][t] = DW_NONE;
    if (k < DW_CLIPS) s->clip[k].used = 0;
}
int dw_clip_copy(dw_song *s, int sc0, int t0, int sc1, int t1)
{
    const int a = s->cell[sc0][t0];
    if (a >= DW_CLIPS || (sc0 == sc1 && t0 == t1)) return -1;
    const int b = dw_clip_new(s, sc1, t1, s->clip[a].len);
    if (b < 0) return -1;
    s->clip[b] = s->clip[a];
    return b;
}

/* ---- notes --------------------------------------------------------------------------- */

static int before(const dw_note *a, const dw_note *b) { return a->at != b->at ? a->at < b->at : a->key < b->key; }
int dw_note_add(dw_song *s, dw_clip *c, int at, int len, int key, int vel)
{
    (void)s;
    if (at < 0 || at >= c->len || key < 0 || key > 127) return -1;
    const dw_note x = { (uint16_t)at, (uint16_t)dw_clampi(len, 1, DW_MAXLEN), (uint8_t)key, (uint8_t)vel };
    int           i = 0;
    while (i < c->n && before(&c->note[i], &x)) i++;
    if (i < c->n && c->note[i].at == x.at && c->note[i].key == x.key) { c->note[i] = x; return i; } /* the same place: instead of it */
    if (c->n >= DW_NOTES) return -1;
    memmove(&c->note[i + 1], &c->note[i], (size_t)(c->n - i) * sizeof x);
    c->note[i] = x;
    c->n++;
    return i;
}
void dw_note_del(dw_clip *c, int i)
{
    if (i < 0 || i >= c->n) return;
    memmove(&c->note[i], &c->note[i + 1], (size_t)(c->n - 1 - i) * sizeof c->note[0]);
    c->n--;
}
int dw_note_move(dw_clip *c, int i, int at, int key)
{
    if (i < 0 || i >= c->n) return -1;
    dw_note x = c->note[i];
    x.at = (uint16_t)dw_clampi(at, 0, c->len - 1);
    x.key = (uint8_t)dw_clampi(key, 0, 127);
    for (int k = 0; k < c->n; k++) if (k != i && c->note[k].at == x.at && c->note[k].key == x.key) return i; /* taken */
    while (i > 0 && before(&x, &c->note[i - 1])) { c->note[i] = c->note[i - 1]; i--; }
    while (i + 1 < c->n && before(&c->note[i + 1], &x)) { c->note[i] = c->note[i + 1]; i++; }
    c->note[i] = x;
    return i;
}
int dw_note_find(const dw_clip *c, int at, int key)
{
    int k = -1;
    for (int i = 0; i < c->n && c->note[i].at <= at; i++) if (c->note[i].key == key && at < c->note[i].at + c->note[i].len) k = i;
    return k;
}
static void sorted(dw_clip *c) /* and of two in one place one is left */
{
    for (int i = 1; i < c->n; i++) {
        const dw_note x = c->note[i];
        int           k = i;
        for (; k > 0 && before(&x, &c->note[k - 1]); k--) c->note[k] = c->note[k - 1];
        c->note[k] = x;
    }
    int n = 0;
    for (int i = 0; i < c->n; i++) if (!n || c->note[i].at != c->note[n - 1].at || c->note[i].key != c->note[n - 1].key) c->note[n++] = c->note[i];
    c->n = (uint16_t)n;
}
void dw_clip_len(dw_clip *c, int len)
{
    const int was = c->len, had = c->n;
    len = dw_clampi(len, DW_STEP, DW_MAXLEN);
    if (len > was) {
        for (int at = was; at < len; at += was)
            for (int i = 0; i < had; i++) {
                const int to = c->note[i].at + at;
                if (c->note[i].at >= was || to >= len || c->n >= DW_NOTES) continue;
                c->note[c->n] = c->note[i];
                c->note[c->n++].at = (uint16_t)to;
            }
        for (int l = 0; l < DW_LANES; l++) for (int i = was / DW_STEP; i < len / DW_STEP; i++) c->lane[l][i] = c->lane[l][i % (was / DW_STEP)];
        c->len = (uint16_t)len;
        sorted(c);
    }
    /* shorter: what is past the end stays where it is, unheard, and comes back with the length */
    c->len = (uint16_t)len;
}
void dw_quantize(dw_clip *c, int grid, int percent)
{
    if (grid < 1) return;
    for (int i = 0; i < c->n; i++) {
        const int at = c->note[i].at, to = (at + grid / 2) / grid * grid, d = (to - at) * percent;
        int       now = at + (d + (d < 0 ? -50 : 50)) / 100;
        if (now >= c->len) now = at < c->len ? 0 : at; /* the end of the loop is its beginning */
        c->note[i].at = (uint16_t)now;
    }
    sorted(c);
}
void dw_transpose(dw_clip *c, int by)
{
    for (int i = 0; i < c->n; i++) if (c->note[i].key + by < 0 || c->note[i].key + by > 127) return;
    for (int i = 0; i < c->n; i++) c->note[i].key = (uint8_t)(c->note[i].key + by);
}

/* ---- the movement of knobs --------------------------------------------------------------- */

int dw_lane_of(dw_clip *c, int what, int make)
{
    for (int i = 0; i < DW_LANES; i++) if (c->lane_of[i] == what) return i;
    if (!make) return -1;
    for (int i = 0; i < DW_LANES; i++) if (c->lane_of[i] == DW_NONE) { memset(c->lane[i], DW_HOLD, DW_STEPS); c->lane_of[i] = (uint8_t)what; return i; }
    return -1;
}
void dw_lane_set(dw_clip *c, int lane, int step, int v)
{
    if (lane < 0 || lane >= DW_LANES || step < 0 || step >= DW_STEPS) return;
    c->lane[lane][step] = (uint8_t)v;
    if (v != DW_HOLD) return;
    for (int i = 0; i < DW_STEPS; i++) if (c->lane[lane][i] != DW_HOLD) return;
    c->lane_of[lane] = DW_NONE; /* nothing left in it */
}

/* ---- the table ------------------------------------------------------------------------------ */

int dw_file_of(dw_song *s, const char *path)
{
    if (strlen(path) >= DW_PATH) return -1;
    for (int i = 0; i < DW_FILES; i++) if (!strcmp(s->file[i], path)) return i;
    uint32_t used = 0; /* a place nobody points at is free */
    for (int k = 0; k < DW_CLIPS; k++) if (s->clip[k].used) for (int i = 0; i < s->clip[k].nreg; i++) used |= 1u << s->clip[k].reg[i].file;
    for (int i = 0; i < DW_FILES; i++) if (!s->file[i][0] || !(used >> i & 1)) { put_name(s->file[i], DW_PATH, path); return i; }
    return -1;
}
int dw_scene_ins(dw_song *s, int at)
{
    if (s->nsc >= DW_SCENES || at < 0 || at > s->nsc) return -1;
    memmove(&s->sc[at + 1], &s->sc[at], (size_t)(DW_SCENES - 1 - at) * sizeof s->sc[0]);
    memmove(s->cell[at + 1], s->cell[at], (size_t)(DW_SCENES - 1 - at) * sizeof s->cell[0]);
    memset(&s->sc[at], 0, sizeof s->sc[0]);
    s->sc[at].rep = 1;
    memset(s->cell[at], DW_NONE, sizeof s->cell[0]);
    s->nsc++;
    return at;
}
void dw_scene_del(dw_song *s, int at)
{
    if (at < 0 || at >= s->nsc) return;
    for (int t = 0; t < DW_TRACKS; t++) dw_clip_kill(s, at, t);
    memmove(&s->sc[at], &s->sc[at + 1], (size_t)(DW_SCENES - 1 - at) * sizeof s->sc[0]);
    memmove(s->cell[at], s->cell[at + 1], (size_t)(DW_SCENES - 1 - at) * sizeof s->cell[0]);
    memset(s->cell[DW_SCENES - 1], DW_NONE, sizeof s->cell[0]);
    s->sc[DW_SCENES - 1] = (dw_scene){ .rep = 1 };
    if (s->nsc > 1) s->nsc--;
}
void dw_scene_dup(dw_song *s, int at)
{
    if (dw_scene_ins(s, at + 1) < 0) return;
    s->sc[at + 1] = s->sc[at];
    for (int t = 0; t < DW_TRACKS; t++) (void)dw_clip_copy(s, at, t, at + 1, t);
}
void dw_track_del(dw_song *s, int t)
{
    if (t < 0 || t >= s->ntr || s->ntr <= 1) return;
    for (int i = 0; i < DW_SCENES; i++) {
        dw_clip_kill(s, i, t);
        memmove(&s->cell[i][t], &s->cell[i][t + 1], (size_t)(DW_TRACKS - 1 - t));
        s->cell[i][DW_TRACKS - 1] = DW_NONE;
    }
    memmove(&s->tr[t], &s->tr[t + 1], (size_t)(DW_TRACKS - 1 - t) * sizeof s->tr[0]);
    dw_track_init(s, DW_TRACKS - 1, DK_VA);
    s->ntr--;
}

static int hold(int *bad, int v, int a, int b) { if (v < a || v > b) { *bad = 1; return dw_clampi(v, a, b); } return v; }
int dw_song_ok(dw_song *s)
{
    int     bad = 0;
    uint8_t seen[DW_CLIPS] = { 0 };
    s->tempo = (uint16_t)hold(&bad, s->tempo, 200, 3000);
    if (s->den != 2 && s->den != 4 && s->den != 8 && s->den != 16) { s->den = 4; bad = 1; }
    s->num = (uint8_t)hold(&bad, s->num, 1, 16);
    s->swing = (uint8_t)hold(&bad, s->swing, 0, 100);
    s->ntr = (uint8_t)hold(&bad, s->ntr, 1, DW_TRACKS);
    s->nsc = (uint8_t)hold(&bad, s->nsc, 1, DW_SCENES);
    for (int i = 0; i < DG_N; i++) s->g[i] = (uint8_t)hold(&bad, s->g[i], 0, dw_ginfos[i].max);
    for (int t = 0; t < DW_TRACKS; t++) {
        dw_track *r = &s->tr[t];
        r->kind = (uint8_t)hold(&bad, r->kind, 0, DK_KINDS - 1);
        for (int i = 0; i < dw_npinfos; i++) if (dw_pinfos[i].kinds >> r->kind & 1) r->p[dw_pinfos[i].id] = (uint8_t)hold(&bad, r->p[dw_pinfos[i].id], 0, dw_pinfos[i].max);
        r->chan &= 15;
        r->name[DW_NAME - 1] = r->inst[DW_PATH - 1] = r->out[sizeof r->out - 1] = 0;
    }
    for (int i = 0; i < DW_SCENES; i++) {
        s->sc[i].rep = (uint8_t)hold(&bad, s->sc[i].rep, 1, 64);
        s->sc[i].bars = (uint8_t)hold(&bad, s->sc[i].bars, 0, 64);
        for (int t = 0; t < DW_TRACKS; t++) {
            uint8_t *k = &s->cell[i][t];
            if (*k == DW_NONE) continue;
            if (*k >= DW_CLIPS || !s->clip[*k].used || seen[*k]) { *k = DW_NONE; bad = 1; continue; } /* a clip lies in one cell */
            seen[*k] = 1;
        }
    }
    for (int k = 0; k < DW_CLIPS; k++) {
        dw_clip *c = &s->clip[k];
        if (!c->used) continue;
        if (!seen[k]) { c->used = 0; bad = 1; continue; }
        c->len = (uint16_t)hold(&bad, c->len, DW_STEP, DW_MAXLEN);
        c->n = (uint16_t)hold(&bad, c->n, 0, DW_NOTES);
        c->nreg = (uint8_t)hold(&bad, c->nreg, 0, DW_REGS);
        for (int i = 0; i < c->n; i++) { c->note[i].key &= 127; c->note[i].vel &= 127; if (!c->note[i].vel) c->note[i].vel = 1; if (!c->note[i].len) c->note[i].len = 1; }
        sorted(c);
        for (int i = 0; i < c->nreg; i++) if (c->reg[i].file >= DW_FILES) { c->reg[i].file = 0; bad = 1; }
    }
    return bad;
}

/* ---- back and forth ----------------------------------------------------------------------------- */

static void keep(dw_past *p, const dw_song *s, int clip)
{
    p->clip = (uint8_t)clip;
    p->nsc = s->nsc;
    memcpy(p->sc, s->sc, sizeof p->sc);
    memcpy(p->cell, s->cell, sizeof p->cell);
    p->live = clip < DW_CLIPS && s->clip[clip].used;
    if (clip < DW_CLIPS) p->c = s->clip[clip];
}
void dw_mark(dw_undo *u, const dw_song *s, int clip)
{
    if (u->at == DW_UNDO) { memmove(&u->p[0], &u->p[1], sizeof u->p[0] * (DW_UNDO - 1)); u->at--; }
    keep(&u->p[u->at++], s, clip);
    u->n = u->at;
}
int dw_undo_step(dw_undo *u, dw_song *s, int forward)
{
    if (forward ? u->at >= u->n : u->at <= 0) return 0;
    dw_past *p = &u->p[forward ? u->at : u->at - 1];
    /* what is now goes where the past was: the way back */
    keep(&u->now, s, p->clip);
    s->nsc = p->nsc;
    memcpy(s->sc, p->sc, sizeof p->sc);
    memcpy(s->cell, p->cell, sizeof p->cell);
    if (p->clip < DW_CLIPS) s->clip[p->clip] = p->c;
    /* a clip taken out of a cell keeps what it had until its place is wanted */
    for (int k = 0; k < DW_CLIPS; k++) s->clip[k].used = 0;
    for (int i = 0; i < DW_SCENES; i++) for (int t = 0; t < DW_TRACKS; t++) if (s->cell[i][t] < DW_CLIPS) s->clip[s->cell[i][t]].used = 1;
    *p = u->now;
    u->at += forward ? 1 : -1;
    return 1;
}
