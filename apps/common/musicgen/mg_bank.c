/* MUSICGEN - see mg_bank.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_bank.h"
#include "mg_math.h"

/*
 * "MGB4", u32 size, u16 sounds, binds, regions, 0.
 * A sound, 12 bytes: u32 where, u32 bytes, u32 where its noise begins.
 * A bind, 96: which part of which place plays which regions.
 * It is measurements (mg_live.c), or, with 0 for the noise, a recording: u32
 * samples, then left and right: i16 first, u8 step, 0, and IMA nibbles.  The
 * top bit of the samples says that there is one side only.
 * A bind of style 255 is not for a place: its name is one of k_own, and every
 * part that would play that preset plays the bind's regions.
 * A region, 28: sound, keys from and to, flags; f32 root, shift, tone, attack, release, gain.
 */
enum { R_LOOP = 1, R_FULL = 2, R_TURN1 = 4, R_WEAVE = 8, R_HARD = 16, R_WIDE = 32, R_READY = 64, R_TURN2 = 128 };
enum { B_VARIANTS = 1, B_DRUM = 2, B_LEVEL = 4 }; /* of a bind; B_LEVEL: its level is the level, not a difference */
#define SNDB 12
#define BINDB 96
#define REGB 28
static int      r16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t r32(const uint8_t *p) { return (uint32_t)r16(p) | (uint32_t)r16(p + 2) << 16; }
static float    rf(const uint8_t *p) { union { uint32_t u; float f; } x = { r32(p) }; return x.f; }
static const uint8_t *snd_at(const mg_bank *b, int i) { return b->f + 16 + SNDB * i; }
static const uint8_t *bind_at(const mg_bank *b, int i) { return b->f + 16 + SNDB * b->ns + BINDB * i; }
static const uint8_t *reg_at(const mg_bank *b, int i) { return b->f + 16 + SNDB * b->ns + BINDB * b->nb + REGB * i; }

/* a damaged file must not be walked out of */
static int sound_ok(const uint8_t *z, uint32_t size, uint32_t noise)
{
    uint32_t p = 4;
    if (!noise) {
        if (size < 76) return 0;
        const uint32_t n = r32(z) & 0x7fffffffu;
        return !(n & 7) && n < 1u << 20 && size >= (r32(z) >> 31 ? 8 + n / 2 : 12 + n);
    }
    if (size < 8 || r16(z + 2) > 2000 || r16(z) * 16 < 8192) return 0;
    for (int i = r16(z + 2); i > 0; i--) { if (p + 10 > size || !r16(z + p)) return 0; p += 10u + 4u * ((uint32_t)r16(z + p) - 1u); }
    if (p != noise) return 0;
    for (int k = 0; k < 2; k++) {
        if (p >= size || z[p] > 40 || !z[p]) return 0;
        for (int i = z[p++]; i > 0; i--) { if (p + 3 > size || !r16(z + p)) return 0; p += 3u + 3u * (uint32_t)r16(z + p); }
    }
    return p <= size;
}
int mg_bank_init(mg_bank *b, const uint8_t *f, uint32_t size, mg_inst *inst)
{
    uint8_t *z = (uint8_t *)inst;
    int      i;
    for (size_t k = 0; k < sizeof *inst * MG_DECKS * MG_DECK; k++) z[k] = 0;
    b->inst = inst; b->f = 0;
    if (size < 16 || f[0] != 'M' || f[1] != 'G' || f[2] != 'B' || f[3] != '4' || r32(f + 4) != size) return 0;
    b->ns = r16(f + 8); b->nb = r16(f + 10); b->nr = r16(f + 12);
    if (16u + SNDB * (uint32_t)b->ns + BINDB * (uint32_t)b->nb + REGB * (uint32_t)b->nr > size) return 0;
    b->f = f;
    for (i = 0; i < b->ns; i++) { const uint8_t *p = snd_at(b, i); const uint32_t o = r32(p), n = r32(p + 4); if (o > size || n > size - o || !sound_ok(f + o, n, r32(p + 8))) goto bad; }
    for (i = 0; i < b->nb; i++) { const uint8_t *p = bind_at(b, i); if (!p[2] || p[2] > MG_REGIONS || r16(p + 4) + p[2] > b->nr || p[27] || p[67] || p[91]) goto bad; }
    for (i = 0; i < b->nr; i++) if (reg_at(b, i)[0] >= b->ns || !(reg_at(b, i)[3] & R_READY) != !!r32(snd_at(b, reg_at(b, i)[0]) + 8)) goto bad;
    return 1;
bad:
    b->f = 0;
    return 0;
}

static const struct { char id[10]; int16_t syn; } k_own[] = {
    { "piano", MGS_PIANO }, { "epiano", MGS_EPIANO }, { "vibes", MGS_VIBES }, { "glock", MGS_CRYSTAL }, { "bass", MGS_UPRIGHT }, { "sax", MGS_SAX }, { "mute", MGS_TRUMPET },
    { "flute", MGS_FLUTE }, { "strings", MGS_STRINGS }, { "choir", MGS_CHOIR }, { "nylon", MGS_NYLON }, { "jazz", MGS_JGUITAR }, { "dist", MGS_DIST }, { "808", MGS_KIT808 },
    { "el", MGS_KITEL }, { "std", MGS_KITSTD }, { "brush", MGS_KITBRUSH }, { "chip", MGS_KITCHIP }, { "swell", MGS_SWELL }, { "chipswe", MGS_CHIPSWELL } };
static int named(const char *id, const char *t) { int k = 0; while (id[k] && id[k] == t[k]) k++; return id[k] == t[k]; }
static int own(const char *id) { for (unsigned i = 0; i < sizeof k_own / sizeof k_own[0]; i++) if (named(k_own[i].id, id)) return k_own[i].syn; return -1; }

int mg_bank_dress(mg_bank *b, mg_comp *c, int deck)
{
    const int st = (int)(c->style - mg_styles);
    int       n = 0;
    static mg_region pool[MG_DECKS][MG_POOL];
    int       used = 0;
    if (!b->f) return 0;
    for (int i = 0; i < MG_DECK; i++) b->inst[deck * MG_DECK + i].n = 0; /* nobody plays them yet: the piece has not begun */
    for (int q = 0; q < b->nb; q++) {
        const uint8_t *p = bind_at(b, q);
        const int any = p[0] == 255 && st, syn = any ? own((const char *)p + 20) : -1;
        if (any ? syn < 0 : p[0] != st || p[1] != c->isub) continue;
        for (int i = 0; i < c->ntr; i++) {
            mg_track   *t = &c->tr[i];
            const char *id = (const char *)p + 20;
            int         k, slot = deck * MG_DECK + i;
            if (any ? t->syn != syn : !named(id, t->id)) continue;
            mg_inst *in = &b->inst[slot];
            if (used + p[2] > MG_POOL) continue;
            in->r = &pool[deck][used];
            in->va = p[3] & B_VARIANTS; in->drum = p[3] & B_DRUM;
            const float was = t->vol;
            t->vol = rf(p + 8) + (p[3] & B_LEVEL ? 0 : was);
            t->alt = t->syn; t->alttune = t->tune; t->altvol = was - t->vol;
            t->syn = (int16_t)(MGB_FIRST + slot); t->tune = (int16_t)r16(p + 6);
            if (!any) { t->rev = rf(p + 12); t->dly = rf(p + 16); }
            if (p[28]) { t->ru = (const char *)p + 28; t->en = (const char *)p + 68; }
            for (k = 0; k < p[2]; k++) {
                const uint8_t *r = reg_at(b, r16(p + 4) + k), *z = snd_at(b, r[0]);
                mg_region     *o = &pool[deck][used + k];
                const float    tone = rf(r + 12);
                float          sh = rf(r + 8);
                if (tone > 0) { /* to the tonic or the fifth, whichever is nearer */
                    double best = 99;
                    for (int f = 0; f < 8; f += 7) { double d = mg_mod(c->key, 12) + f - (double)tone + 18; d -= 12 * mg_floor(d / 12); d -= 6; if (mg_abs(d) < mg_abs(best)) best = d; }
                    sh += (float)best;
                }
                o->z = b->f + r32(z); o->nz = o->z + r32(z + 8); o->shift = sh; o->gain = rf(r + 24);
                o->kl = r[1]; o->kh = r[2]; o->full = r[3] & R_FULL; o->hard = r[3] & R_HARD; o->wide = r[3] & R_WIDE; o->ready = r[3] & R_READY; o->turn = r[3] & R_TURN1 ? 1 : r[3] & R_TURN2 ? 2 : 0; o->loop = r[3] & R_LOOP ? r[3] & R_WEAVE ? 2 : 1 : 0;
                o->still = (uint8_t)any;
                o->root = rf(r + 4); o->a = rf(r + 16); o->r = rf(r + 20);
            }
            in->n = p[2]; used += p[2];
            n += !any;
        }
    }
    c->opt_real = n > 0;
    return n;
}
