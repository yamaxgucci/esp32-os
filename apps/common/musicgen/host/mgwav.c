/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Renders a piece to a stereo WAV on the host.
 *   mgwav out.wav style sub seed seconds intensity valence tension [level] [solo track id | -] [dry]
 *         LOOSE=1, TREBLE=dB, BANK=file and VOX=file (the melody is sung) come from the environment
 *   mgwav out.wav to seconds script [bank]   crossings: script is "sec:style/sub/seed,..."
 *   mgwav out.wav note <synth number> <key> <velocity> <seconds> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../mg_live.h"
#include "../mg_player.h"
#ifdef MG_METER
double mg_meter[32][4];
#endif
static mg_comp c[3];
static mg_ev   ev[MG_MAXEV * 4];
static mg_bank  bank;
static mg_inst  inst[32];
static mg_bank *load(const char *p)
{
    static uint8_t f[4 << 20];
    FILE *h = fopen(p, "rb");
    if (!h) return 0;
    const uint32_t n = (uint32_t)fread(f, 1, sizeof f, h);
    fclose(h);
    if (!mg_bank_init(&bank, f, n, inst)) return 0;
    return &bank;
}
static mg_live *live(void) { size_t f; mg_live *l = malloc(mg_live_size(&f)); mg_live_init(l, malloc(f)); return l; }
static mg_sing *singer(mg_synth *s) /* VOX=file */
{
#ifndef MG_SMALL
    static uint8_t x[1 << 20]; static int16_t ring[6 * MG_RATE];
    FILE *h = getenv("VOX") ? fopen(getenv("VOX"), "rb") : 0;
    if (!h) return 0;
    mg_sing *g = malloc(mg_sing_size());
    if (!mg_sing_init(g, x, (uint32_t)fread(x, 1, sizeof x, h), ring, 6 * MG_RATE)) { printf("no voice\n"); exit(1); }
    fclose(h); mg_synth_sung(s, mg_sing_table(g));
    return g;
#else
    (void)s; return 0;
#endif
}
static void choose(mg_player *p, const char *t) /* style/sub/seed */
{
    char st[40], *su, *z;
    strcpy(st, t); su = strchr(st, '/'); *su++ = 0; z = strchr(su, '/'); *z++ = 0;
    p->set.style = p->set.sub = 0;
    while (strcmp(mg_styles[p->set.style].id, st)) p->set.style++;
    while (strcmp(mg_styles[p->set.style].subs[p->set.sub], su)) p->set.sub++;
    p->set.seed = (uint32_t)atoi(z);
}
static void head(FILE *f, uint32_t n)
{
    uint32_t h[11] = { 0x46464952, 36 + n * 4, 0x45564157, 0x20746d66, 16, 0x20001, MG_RATE, MG_RATE * 4, 0x100004, 0x61746164, n * 4 };
    fseek(f, 0, SEEK_SET); fwrite(h, 1, 44, f);
}
int main(int n, char **v)
{
    static int16_t o[MG_BLOCK * 8 * 2];
    int            level = n > 9 ? atoi(v[9]) : 2, mx = 0;
    size_t         lines;
    FILE          *f = fopen(v[1], "wb");
    uint32_t       fr = 0, end;
    head(f, 0);
    if (!strcmp(v[2], "note")) {
        mg_synth *s = malloc(mg_synth_size(2, &lines));
        mg_synth_init(s, 2, malloc(lines));
        const int sy = atoi(v[3]);
        mg_chan ch = { .syn = (int16_t)sy, .env = .5f, .decay = .3f, .drum = sy >= MGS_SKINS && sy < MGV_FIRST };
        mg_room r = { 1, 2, .3f, .02f, .4f, .4f, 3000, 18000, 1, 0, 0 };
        mg_synth_piece(s, &ch, 1, &r); mg_synth_fade(s, 1, .001f);
        mg_synth_render(s, o, MG_BLOCK, 2);
        mg_sev e = { 64, (float)(atof(v[6]) * MG_RATE), 0, 0, 0, (uint8_t)atoi(v[4]), (uint8_t)atoi(v[5]), 0, 0 };
        mg_synth_push(s, &e);
        for (end = (uint32_t)((atof(v[6]) + 1) * MG_RATE); fr < end; fr += MG_BLOCK) { mg_synth_render(s, o, MG_BLOCK, 2); fwrite(o, 4, MG_BLOCK, f); }
        head(f, fr); fclose(f);
#ifdef MG_METER
        printf("%g %g %g %g\n", mg_meter[0][0] / fr, mg_meter[0][1] / fr, mg_meter[0][2] / fr, mg_meter[0][3] / fr);
#endif
        return 0;
    }
    if (!strcmp(v[2], "to")) {
        mg_synth *s = malloc(mg_synth_size(1, &lines));
        mg_player p;
        mg_synth_init(s, 1, malloc(lines)); mg_synth_bank(s, inst, live());
        mg_player_init(&p, c, s, ev, n > 5 ? load(v[5]) : 0); p.sing = singer(s); p.set.voice = p.sing != 0;
        char *t = strtok(v[4], ","); int was = 0;
        for (end = (uint32_t)(atof(v[3]) * MG_RATE); fr < end; fr += MG_BLOCK * 8) {
            while (t && fr >= atof(t) * MG_RATE) { choose(&p, strchr(t, ':') + 1); mg_player_start(&p); printf("%.1f ask %s\n", (double)fr / MG_RATE, t); t = strtok(0, ","); }
            while (mg_player_step(&p)) { }
            mg_synth_render(s, o, MG_BLOCK * 8, 2);
            const int st = p.crossing + 4 * p.turned * !!p.crossing;
            if (st != was) printf("%.1f %s\n", (double)fr / MG_RATE, p.crossing ? p.turned ? "turned" : p.crossing == 1 ? "crossing" : "composed" : "over"), was = st;
            if (mg_synth_active(s) > mx) mx = mg_synth_active(s);
            fwrite(o, 4, MG_BLOCK * 8, f);
        }
        head(f, fr); fclose(f); printf("voices %d\n", mx);
        return 0;
    }
    mg_synth *s = malloc(mg_synth_size(level, &lines));
    mg_player p;
    mg_synth_init(s, level, malloc(lines));
    mg_synth_bank(s, inst, live());
    mg_player_init(&p, c, s, ev, getenv("BANK") ? load(getenv("BANK")) : 0); p.sing = singer(s); p.set.voice = p.sing != 0;
    while (strcmp(mg_styles[p.set.style].id, v[2])) p.set.style++;
    while (strcmp(mg_styles[p.set.style].subs[p.set.sub], v[3])) p.set.sub++;
    p.set.seed = (uint32_t)atoi(v[4]);
    p.set.intensity = (float)atof(v[6]); p.set.valence = (float)atof(v[7]); p.set.tension = (float)atof(v[8]);
    if (getenv("LOOSE")) p.set.free_hits = atoi(getenv("LOOSE"));
    if (getenv("TREBLE")) mg_synth_treble(s, (float)atof(getenv("TREBLE")));
    mg_player_prepare(&p);
    mg_player_start(&p);
    clock_t t0 = clock();
    if (n > 10 && v[10][0] != '-') { /* once the piece is there */
        while (p.wait) { (void)mg_player_step(&p); mg_synth_render(s, o, MG_BLOCK, 2); }
        for (int i = 0; i < p.c->ntr; i++) if (!strcmp(p.c->tr[i].id, v[10])) p.solo = 1u << i;
        mg_player_mix(&p);
    }
    double sumv = 0; int cnt = 0;
    for (end = (uint32_t)(atof(v[5]) * MG_RATE); fr < end; fr += MG_BLOCK * 8) {
        while (mg_player_step(&p)) { }
        mg_synth_render(s, o, MG_BLOCK * 8, 2);
        const int k = mg_synth_active(s); if (k > mx) mx = k; sumv += k; cnt++;
        fwrite(o, 4, MG_BLOCK * 8, f);
    }
    head(f, fr); fclose(f);
#ifdef MG_METER
    for (int i = 0; i < p.c->ntr; i++) printf("%s %g %g %g %g\n", p.c->tr[i].id, mg_meter[i][0] / fr, mg_meter[i][1] / fr, mg_meter[i][2] / fr, mg_meter[i][3] / fr);
    return 0;
#endif
    printf("%s/%s voices max %d avg %.1f, %.2f s of work for %s s; state %u + lines %u, comp %u\n", v[2], v[3], mx, sumv / cnt, (double)(clock() - t0) / CLOCKS_PER_SEC, v[5], (unsigned)mg_synth_size(level, 0), (unsigned)lines, (unsigned)sizeof c[0]);
    return 0;
}
