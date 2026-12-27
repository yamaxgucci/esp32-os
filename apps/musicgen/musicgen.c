/*
 * MUSICGEN - music that composes itself, for a 320x240 screen.
 *
 *   musicgen                      the program
 *   musicgen play                 the same, already playing
 *   musicgen OUT.WAV sec=20       no screen: twenty seconds into a file, and
 *                                 what they cost
 *
 *   style=0..4 place=0..6 seed=N force=0..100 level=0|1  what to start with
 *   pcm0 | pcmmix | pcmnull | ...                        where it sounds
 *   en | ru                                              the language
 *   sounds=0|1 voice=0|1                                 MUSICGEN.BNK and MUSICGEN.VOX, if there
 *   tour=N hop=N                                         another place every N seconds, the hop-th from here
 *   quit=N                                               leave after N seconds
 *
 * Two threads.  This one composes, paints and listens to the fingers;
 * another renders sound and does nothing else.  Between them are a queue with
 * one writer and one reader and a few words that are written whole, so there
 * is no lock and a slow repaint cannot be heard: the composer stays two bars
 * ahead.
 *
 * This file and the rest of apps/musicgen are the program: a screen, settings
 * and an output for sound.  What composes and plays is the engine in
 * apps/common/musicgen, which has another licence.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifdef MG_SMALL /* letting the card go is as old as this */
#define AG_APP_ABI_MINOR 77u
#endif
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>

#include "ag_pcm.h"
#include "mg_live.h"
#include "mg_ui.h"

/* A third of it is for reading MUSICGEN.BNK into, should the kernel not know
 * how to show a file where it lies in flash. */
#ifdef MG_SMALL
/* No external memory: everything comes from the internal kind, piece by piece. */
AG_APP_SIZED("MUSICGEN", "1.3", "argon", 0, 8 * 1024, 4 * 1024);
#define PIECES 1
#define BAND 8
#define get(n) ag_malloc_caps(n, AG_MEM_FAST)
#else
AG_APP_SIZED("MUSICGEN", "1.3", "argon", 0, 10 * 1024, 768 * 1024);
#define PIECES 3 /* two may play at once, the third is for trying */
#define BAND 16
#define get(n) ag_malloc(n)
#endif

#define CHUNK 256 /* frames a turn: 11.6 ms */
#ifdef MG_SMALL
#define AHEAD 2   /* turns the output holds: what the converter's own ring takes */
#else
#define AHEAD 12  /* the mixer's ring takes sixteen; a crossing, two pieces at once, falls 125 ms behind (S3) */
#endif

static mg_player     s_p;
static mg_ui         s_ui;
static mg_bank       s_bank;
#ifndef MG_SMALL
static mg_sing      *s_sing;
#endif
static mg_inst       s_inst[MG_DECKS * MG_DECK];
static ag_pcm_t      s_out;
static int16_t       s_pcm[CHUNK * 2];
static uint16_t      s_band[MG_W * BAND];
static char          s_sink[AG_PATH_MAX];
static volatile int  s_run;
static volatile int  s_whole;
static volatile int  s_load;    /* percent, smoothed */
static volatile uint32_t s_worst;
static int32_t       s_behind;  /* microseconds late */
static volatile uint32_t s_deepest;
static volatile int  s_loudest; /* so silence can be told from a dead wire */
static int           s_voices, s_level = -1;
static ag_sem_t      s_go;      /* a turn begins: the second core may join in */

static unsigned internal_free(void) { ag_meminfo_t m; ag_meminfo(&m); return (unsigned)m.fast_free; }
static uint32_t chunk_us(void) { return (uint32_t)(CHUNK * 1000000ull / MG_RATE); }

/* One chunk into the sink.  When the chip cannot keep up, the quietest voices
 * go - a thinner chord is not noticed and a gap is. */
static void sound_turn(int top)
{
    static int calm, mean; /* mean: how long a turn takes with everything, 1/16 % */
    const ag_time_t t = ag_micros();
    if (s_go) ag_sem_give(s_go);
    mg_synth_render(s_p.s, s_pcm, CHUNK, 2);
    const uint32_t us = (uint32_t)(ag_micros() - t);
    const int      pc = (int)(us * 100u / chunk_us());
    ag_pcm_mark_render(&s_out, us);
    if (us > s_worst) s_worst = us;
    s_load += (pc * 16 - s_load) / 16; /* sixteenths of a percent */
    if (s_out.sink != AG_PCM_SINK_WAV) {
        /* What the output holds is there to be used: a chord starting is paid
         * for out of it, and nobody hears.  Voices go only when a third of it
         * is spent and it is still getting later, for each is a note cut short;
         * they come back as soon as the time is made up.  Late
         * by the clock: the mixer and a sound card's driver take their time as
         * well, and the rendering alone would not show it. */
        const int32_t late = (int32_t)(ag_micros() - s_out.next_due), turn = (int32_t)chunk_us();
        s_behind = late > 0 ? late : 0;
        if ((uint32_t)s_behind > s_deepest) s_deepest = (uint32_t)s_behind;
        const int on = mg_synth_active(s_p.s);
        calm++;
        const int deep = s_behind > AHEAD / 2 * turn; /* then it is not enough to get no later */
        if (s_behind > AHEAD / 4 * turn && mean > (deep ? 85 : 98) * 16) {
            /* as many as fit, at once, and then time for them to fade: taking
             * one a turn until it helps takes twice as many as it should */
            if (calm > 7) {
                const int fit = on * (deep ? 80 : 92) * 16 / mean;
                s_voices = fit < 10 ? 10 : fit < on ? fit : on - 1;
                mg_synth_limit(s_p.s, s_voices);
                calm = 0;
            }
        }
        else if (s_behind < AHEAD / 4 * turn && mean < 92 * 16 && s_voices < top && calm > 7) { mg_synth_limit(s_p.s, ++s_voices); calm = 4; }
    }
    for (int i = 0; i < CHUNK * 2; i += 8) { const int a = s_pcm[i] < 0 ? -s_pcm[i] : s_pcm[i]; if (a > s_loudest) s_loudest = a; }
    const ag_time_t w = ag_micros();
    (void)ag_pcm_write(&s_out, s_pcm, CHUNK);
    const uint32_t whole = (uint32_t)(ag_micros() - w) > chunk_us() / 4 ? us : (uint32_t)(ag_micros() - t); /* waiting is not work */
    mean += ((int)(whole * 1600u / chunk_us()) - mean) / 4;
    s_whole += (mean - s_whole) / 16;
    /* It had to wait for room: the output is full, and whatever the clock says nothing is late. */
    if (s_out.sink != AG_PCM_SINK_WAV && ag_micros() - w > chunk_us() / 4 && ag_micros() > s_out.next_due) s_out.next_due = ag_micros();
    /* Time lost to a slow turn is made up, not written off: what the output
     * holds is what it was given at the start, and every turn written off is
     * gone from it for good - a gap a second later (a USB sound card, S3). */
    const ag_time_t due = s_out.next_due;
    ag_pcm_pace_wait(&s_out);
    if (s_out.next_due > due + s_out.chunk_us && s_out.next_due < due + (AHEAD + 4) * s_out.chunk_us) s_out.next_due = due + s_out.chunk_us;
}
/* The second core's half of the sound shares that core with this program's own
 * thread, a millisecond about: a voice begun waits for its next one, and the
 * other core waits with it.  So what takes long there is done in small pieces,
 * and the sound has the time between them. */
static ag_time_t s_since;
static void breathe(void)
{
    if (ag_micros() - s_since < 1000) return;
    ag_delay(2);
    s_since = ag_micros();
}
static void help_thread(void *arg)
{
    (void)arg;
    while (s_run) if (ag_sem_take(s_go, 100)) mg_synth_help(s_p.s);
}
static void sound_thread(void *arg)
{
    const int top = (int)(intptr_t)arg;
    /* silence into the output first: so much to be late in */
    for (int i = 0; i < AHEAD; i++) (void)ag_pcm_write(&s_out, s_pcm, CHUNK);
    ag_pcm_pace_start(&s_out);
    while (s_run) sound_turn(top);
}

/* The shop puts the files of a program into a folder of its name beside it:
 * MUSICGEN.AXE, and MUSICGEN\MUSICGEN.BNK.  Looked at last, so that a file
 * a person has put there by hand comes before the one that came along. */
static char s_mine[AG_PATH_MAX];
static const char *beside(const char *self, const char *file)
{
    size_t n = 0;
    ag_strlcpy(s_mine, self, sizeof s_mine);
    while (s_mine[n]) n++;
    if (n > 4 && s_mine[n - 4] == '.') n -= 4;
    if (n + 2 > sizeof s_mine) return s_mine;
    s_mine[n++] = '\\';
    ag_strlcpy(s_mine + n, file, sizeof s_mine - n);
    return s_mine;
}

static const void   *s_map;
static int           s_ejected;
static int bank_load(const char *self)
{
    /* A card first: there is room on it for a fuller bank than C: holds. */
    const char *const at[] = { "A:\\APPS\\MUSICGEN.BNK", "A:\\MUSICGEN.BNK", "D:\\APPS\\MUSICGEN.BNK", "C:\\APPS\\MUSICGEN.BNK", "C:\\MUSICGEN.BNK", beside(self, "MUSICGEN.BNK") };
    for (int i = 0; i < 6; i++) {
        uint64_t len = 0;
        if (AG_HAS(ag_api()->fs, map) && ag_map(at[i], &s_map, &len) == AG_OK) { /* nothing of it takes memory */
            if (mg_bank_init(&s_bank, s_map, (uint32_t)len, s_inst)) return 2;
            (void)ag_unmap(s_map);
        }
        s_map = NULL;
        if (PIECES == 1) continue; /* never into memory */
        const ag_handle_t h = ag_open(at[i], AG_O_RDONLY);
        if (h < 0) continue;
        const int32_t n = (int32_t)ag_seek(h, 0, AG_SEEK_END);
        uint8_t      *f = n > 0 && n < 4 << 20 ? ag_malloc((size_t)n) : NULL;
        int32_t       got = 0;
        (void)ag_seek(h, 0, AG_SEEK_SET);
        while (f && got < n) { const int32_t k = ag_read(h, f + got, (size_t)(n - got > 16384 ? 16384 : n - got)); if (k <= 0) break; got += k; }
        ag_close(h);
        if (!f) continue;
        if (got == n && mg_bank_init(&s_bank, f, (uint32_t)n, s_inst)) return 1;
        ag_printf("musicgen: %s is not a sound bank of this version\n", at[i]);
        ag_free(f);
    }
    return 0;
}

#ifndef MG_SMALL
/* the singer's syllables, 120 KB; without the file, or the room, nobody sings */
static void sing_load(const char *self)
{
    const char *const at[] = { "A:\\APPS\\MUSICGEN.VOX", "D:\\APPS\\MUSICGEN.VOX", "C:\\APPS\\MUSICGEN.VOX", beside(self, "MUSICGEN.VOX") };
    for (int i = 0; i < 4; i++) {
        const ag_handle_t h = ag_open(at[i], AG_O_RDONLY);
        if (h < 0) continue;
        const int32_t n = (int32_t)ag_seek(h, 0, AG_SEEK_END);
        const int     room = 6 * MG_RATE;
        uint8_t      *f = n > 0 && n < 1 << 20 ? ag_malloc((size_t)n) : NULL;
        mg_sing      *g = ag_malloc(mg_sing_size());
        int16_t      *ring = ag_malloc(sizeof *ring * (size_t)room);
        int32_t       got = 0;
        (void)ag_seek(h, 0, AG_SEEK_SET);
        while (f && got < n) { const int32_t k = ag_read(h, f + got, (size_t)(n - got > 16384 ? 16384 : n - got)); if (k <= 0) break; got += k; }
        ag_close(h);
        if (f && g && ring && got == n && mg_sing_init(g, f, (uint32_t)n, ring, room)) { s_sing = g; ag_printf("musicgen: a voice from %s\n", at[i]); return; }
        ag_printf(f && g && ring ? "musicgen: %s is not a voice of this version\n" : "musicgen: no memory for the voice in %s\n", at[i]);
        ag_free(f); ag_free(g); ag_free(ring);
    }
}
#endif

/* ---- arguments and settings ---------------------------------------------- */

static int same(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if ((*a | 32) != (*b | 32)) return 0;
    return *a == *b;
}
static int value(const char *a, const char *name, int *out)
{
    int v = 0;
    while (*name) if ((*a++ | 32) != *name++) return 0;
    if (*a++ != '=') return 0;
    while (*a >= '0' && *a <= '9') v = v * 10 + *a++ - '0';
    *out = v;
    return 1;
}
static int is_wav(const char *a)
{
    int n = 0;
    while (a[n]) n++;
    return n > 4 && same(a + n - 4, ".wav");
}

enum { K_STYLE, K_PLACE, K_SEED, K_FORCE, K_LIGHT, K_DREAD, K_SMOOTH, K_TEMPO, K_ARC, K_LOOSE, K_REAL, K_TREBLE, K_VOLUME, K_EN, K_VOICE, NKEYS };
static const char *const k_key[NKEYS] = { "style", "place", "seed", "force", "light", "dread", "smooth", "tempo", "sections", "loose", "sounds", "treble", "volume", "english", "voice" };
static int32_t s_saved[NKEYS];

static int32_t pct(float x) { return (int32_t)(x * 100 + (x < 0 ? -.5f : .5f)); }
static void gather(int32_t *v)
{
    const mg_set *t = &s_p.set;
    v[K_STYLE] = t->style; v[K_PLACE] = t->sub; v[K_SEED] = (int32_t)t->seed;
    v[K_FORCE] = pct(t->intensity); v[K_LIGHT] = pct(t->valence); v[K_DREAD] = pct(t->tension);
    v[K_SMOOTH] = t->smooth; v[K_TEMPO] = pct(t->tempo); v[K_ARC] = t->arc; v[K_LOOSE] = t->free_hits; v[K_REAL] = t->real;
    v[K_TREBLE] = s_ui.treble; v[K_VOLUME] = s_ui.volume; v[K_EN] = s_ui.en; v[K_VOICE] = t->voice;
}
/*
 * Everything the listener has set, in one small file beside the settings:
 * written a few seconds after the last change, for a board is switched off, not
 * left.  The settings above stay what a person can read and write; they are
 * brought up to date when the program ends.
 */
#define QUIET 3000 /* ms without a change */
static uint8_t s_keep[MG_KEEP], s_now[MG_KEEP];
static int     s_nkeep, s_wrote, s_failed;
static int keep_path(char *to, size_t n)
{
    int k = 0;
    if (ag_settings_path(to, n) != AG_OK) return 0;
    while (to[k]) k++;
    if (k < 4 || to[k - 4] != '.') return 0;
    to[k - 3] = 'S'; to[k - 2] = 'E'; to[k - 1] = 'T';
    return 1;
}
static void kept(int put)
{
    char f[AG_PATH_MAX];
    if (!keep_path(f, sizeof f)) return;
    const ag_handle_t h = ag_open(f, put ? AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC : AG_O_RDONLY);
    if (h < 0) return;
    if (put) { if (ag_write(h, s_keep, s_nkeep) != s_nkeep) { s_nkeep = 0; s_failed++; } } /* again, later; not for ever on a full drive */
    else (void)mg_ui_load(&s_ui, s_now, (int)ag_read(h, s_now, sizeof s_now));
    ag_close(h);
}
/* call often; now: do not wait for the listener to settle */
static void keep(int now)
{
    static uint32_t since;
    static int      n;
    static uint32_t sum;
    const int k = mg_ui_save(&s_ui, s_now);
    uint32_t  c = 1;
    int       same_ = k == s_nkeep;
    for (int i = 0; i < k; i++) { c = c * 31 + s_now[i]; same_ &= s_now[i] == s_keep[i]; }
    if (c != sum || k != n) { sum = c; n = k; since = ag_millis(); }
    if (same_ || s_failed > 2 || (!now && ag_millis() - since < QUIET)) return;
    for (int i = 0; i < k; i++) s_keep[i] = s_now[i];
    s_nkeep = k; s_wrote = 1;
    kept(1);
}
static int touched(void) /* since it began, or since the file was last written */
{
    const int k = mg_ui_save(&s_ui, s_now);
    for (int i = 0; i < k; i++) if (s_now[i] != s_keep[i]) return 1;
    return s_wrote;
}
static void keep_from_here(void) /* what the command line asked for is not the listener's wish */
{
    s_nkeep = mg_ui_save(&s_ui, s_keep);
}
static int32_t lim(int32_t x, int32_t a, int32_t b) { return x < a ? a : x > b ? b : x; }
static void load(void)
{
    mg_set *t = &s_p.set;
    int32_t *v = s_saved;
    /* a style chosen and nothing said about the mood: the mood of that style */
    mg_ui_style(&s_ui, (int)lim(ag_setting_get_int(k_key[K_STYLE], 0), 0, MG_NSTYLES - 1));
    gather(v);
    for (int i = 0; i < NKEYS; i++) v[i] = ag_setting_get_int(k_key[i], v[i]);
    t->style = (int)lim(v[K_STYLE], 0, MG_NSTYLES - 1);
    t->sub = (int)lim(v[K_PLACE], 0, mg_styles[t->style].nsub - 1);
    t->seed = (uint32_t)lim(v[K_SEED], 1, 99999);
    t->intensity = (float)lim(v[K_FORCE], 0, 100) / 100; t->valence = (float)lim(v[K_LIGHT], -100, 100) / 100;
    t->tension = (float)lim(v[K_DREAD], 0, 100) / 100;
    t->smooth = (int)lim(v[K_SMOOTH], 0, 120); t->tempo = (float)lim(v[K_TEMPO], 70, 140) / 100;
    t->arc = v[K_ARC] != 0; t->free_hits = v[K_LOOSE] != 0; t->real = v[K_REAL] != 0; t->voice = v[K_VOICE] != 0;
    s_ui.treble = (int)lim(v[K_TREBLE], -12, 6); s_ui.volume = (int)lim(v[K_VOLUME], -30, 6); s_ui.en = v[K_EN] != 0;
    kept(0); /* and with the volumes of the parts, all of it as it was last */
}
/*
 * Only with the music stopped: a write to flash holds the cache, and with it
 * everything that lives in PSRAM, for longer than the sound can wait.
 */
static void save(void)
{
    int32_t v[NKEYS];
    char    s[16];
    gather(v);
    for (int i = 0; i < NKEYS; i++) if (v[i] != s_saved[i]) {
        int32_t x = v[i] < 0 ? -v[i] : v[i];
        int     n = sizeof s - 1;
        s[n] = 0;
        do { s[--n] = (char)('0' + x % 10); x /= 10; } while (x);
        if (v[i] < 0) s[--n] = '-';
        if (ag_setting_set(k_key[i], s + n) == AG_OK) s_saved[i] = v[i];
    }
}

/* ---- the screen ---------------------------------------------------------- */

static int s_shown;
static void present(mg_rect r)
{
    for (int y = r.y; y < r.y + r.h; y += BAND) {
        const mg_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < BAND ? r.y + r.h - y : BAND) };
        mg_ui_band(&s_ui, s_band, q);
        const ag_blit_t b = { .px = s_band, .stride = (uint32_t)q.w * 2, .surf_w = MG_W, .surf_h = MG_H, .x = (uint16_t)q.x, .y = (uint16_t)q.y, .w = (uint16_t)q.w, .h = (uint16_t)q.h };
        const ag_err_t e = ag_gfx_present(&b);
        MG_BREATH();
        if (e != AG_OK && !s_shown) ag_printf("musicgen: the display refused a picture (%d)\n", (int)e);
        s_shown = 1;
    }
}

/* gives back what outlives the program: the mapping and the card */
static int leave(int code)
{
    if (s_map) (void)ag_unmap(s_map);
    if (s_ejected) (void)ag_media(1);
    s_map = NULL; s_ejected = 0;
    return code;
}

int ag_main(int argc, char **argv)
{
    int v[12] = { -1, -1, -1, -1, 20, -1, 0, -1, 0, 1, 0, -1 }; /* style place seed force sec level quit sounds tour hop log voice */
    int wav = 0, playing = 0, lang = -1, chosen = 0;

    (void)ag_power_declare(AG_POWER_FIT_FULL_ONLY, "plays music");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (value(a, "style", &v[0]) || value(a, "place", &v[1]) || value(a, "seed", &v[2]) || value(a, "force", &v[3]) ||
            value(a, "sec", &v[4]) || value(a, "level", &v[5]) || value(a, "quit", &v[6]) || value(a, "sounds", &v[7]) || value(a, "tour", &v[8]) || value(a, "hop", &v[9]) || value(a, "log", &v[10]) || value(a, "voice", &v[11])) continue;
        if (same(a, "play")) { playing = 1; continue; }
        if (same(a, "en") || same(a, "ru")) { lang = same(a, "en"); continue; }
        if (is_wav(a)) wav = 1;
        else if (!same(a, "null") && (a[0] | 32) != 'p' && a[0] != '/' && !same(a, "mix")) {
            ag_printf("musicgen [play] [style=0..4] [place=N] [seed=N] [force=0..100] [en|ru]\n         [pcm0|pcmmix|pcmnull] [level=0|1] [quit=SEC] | OUT.WAV [sec=N]\n");
            return 2;
        }
        ag_strlcpy(s_sink, a, sizeof s_sink);
        chosen = 1;
    }

    /* memory: what the synthesizer walks every sample is asked for from the
     * fast kind, the echoes and the composer live in whatever there is */
    const int bank = v[7] != 0 ? bank_load(argv[0]) : 0;
#ifdef MG_SMALL
    /* The sounds are in flash now, and the card holds 43 KB for its files: it
     * is let go while the music plays - not when it is written to a file. */
    if (!wav && AG_HAS(ag_api()->fs, media) && ag_media(0) == AG_OK) s_ejected = 1;
#endif
    mg_comp *c = get(sizeof *c * PIECES);
    mg_ev   *ev = ag_malloc(sizeof(mg_ev) * MG_MAXEV * 2 * MG_DECKS); /* the arena is never under 16 KB: this is what it is for on a small machine */
    /* The output first, and a little silence into it: a USB sound card takes its
     * buffers when it begins to play, from the same fast memory as everything
     * below, and with that gone it plays nothing and says so only in the log. */
    if (ag_pcm_open(&s_out, chosen ? s_sink : "pcmmix", MG_RATE, 2) != 0) { ag_printf("musicgen: cannot open the sound output\n"); return leave(1); }
    if (!chosen && same(s_out.path, "/dev/pcmnull")) { ag_pcm_close(&s_out); if (ag_pcm_open(&s_out, "pcm0", MG_RATE, 2) != 0) return leave(1); }
    if (s_out.sink != AG_PCM_SINK_WAV) for (int i = 0; i < 4; i++) (void)ag_pcm_write(&s_out, s_pcm, CHUNK);
    size_t   lines = 0;
    s_level = PIECES == 1 ? 0 : v[5] < 0 ? 1 : v[5] > 1 ? 1 : v[5];
    size_t   size = mg_synth_size(s_level, &lines);
    void    *mem = get(lines);
    if (!mem && s_level) { s_level = 0; size = mg_synth_size(0, &lines); mem = ag_malloc(lines); }
    mg_synth *s = ag_malloc_caps(size, AG_MEM_FAST);
    const int fast = s != NULL;
    if (!s) s = ag_malloc(size);
    if (!c || !ev || !mem || !s) {
        ag_meminfo_t m;
        ag_meminfo(&m);
        ag_printf("musicgen: needs %u KB of memory, the largest piece left is %u KB\n",
                  (unsigned)((PIECES * sizeof *c + 2 * MG_DECKS * sizeof(mg_ev) * MG_MAXEV + size + lines) / 1024), (unsigned)(m.arena_largest / 1024));
        return leave(1);
    }
    mg_synth_init(s, s_level, mem);
    s_voices = s_level ? 32 : PIECES == 1 ? 18 : 10;
    mg_live *live = NULL;
    if (bank) {
        size_t       hot = 0;
        const size_t rest = mg_live_size(&hot);
        void        *core = ag_malloc_caps(hot, AG_MEM_FAST);
        const int    quick = core != NULL;
        if (!core) core = ag_malloc(hot);
        live = get(rest);
        if (core && live) mg_live_init(live, core); else live = NULL;
        if (!live) ag_printf("musicgen: no memory for the sounds of the places (%u + %u KB) - playing without them\n", (unsigned)(hot / 1024), (unsigned)(rest / 1024));
        else ag_printf("musicgen: sounds of the places %s; to play them %u KB of %s memory and %u KB more\n", bank == 2 ? "read from flash" : "in memory", (unsigned)(hot / 1024), quick ? "fast" : "ordinary", (unsigned)(rest / 1024));
    }
    mg_synth_bank(s, s_inst, live);
    mg_player_init(&s_p, c, s, ev, live ? &s_bank : NULL);
#ifndef MG_SMALL
    sing_load(argv[0]);
    if (s_sing) { mg_synth_sung(s, mg_sing_table(s_sing)); s_p.sing = s_sing; }
#endif
    mg_ui_init(&s_ui, &s_p, (uint32_t)ag_micros() * 2654435761u);
    load();
    if (v[0] >= 0 || v[1] >= 0) {
        const int st = v[0] >= 0 ? (int)lim(v[0], 0, MG_NSTYLES - 1) : s_p.set.style;
        mg_ui_go(&s_ui, st, (int)lim(v[1], 0, mg_styles[st].nsub - 1));
    }
    if (v[2] > 0) s_p.set.seed = (uint32_t)v[2];
    if (v[3] >= 0) s_p.set.intensity = (float)lim(v[3], 0, 100) / 100;
    if (v[11] >= 0) s_p.set.voice = v[11] != 0;
    if (lang >= 0) s_ui.en = lang;
    keep_from_here();
    mg_synth_treble(s, (float)s_ui.treble);
    mg_synth_master(s, (float)s_ui.volume);

    ag_pcm_set_chunk(&s_out, CHUNK);
    s_ui.nosound = !chosen && same(s_out.path, "/dev/pcmnull");
    ag_printf("musicgen: sound to %s, quality %d, synthesizer in %s memory\n", s_out.path, s_level, fast ? "fast" : "ordinary");

    if (wav) {
        uint32_t render = 0, compose = 0, worst = 0, bars = 0;
        const int turns = (int)lim(v[4], 1, 600) * MG_RATE / CHUNK;
        mg_player_start(&s_p);
        for (int i = 0; i < turns; i++) {
            for (;;) {
                const ag_time_t t = ag_micros();
                const int       did = mg_player_step(&s_p);
                const uint32_t  us = (uint32_t)(ag_micros() - t);
                compose += us;
                if (did) { bars++; if (us > worst) worst = us; } else break;
            }
            sound_turn(s_voices);
            render += s_out.render_us;
            ag_heartbeat();
        }
        ag_pcm_close(&s_out);
        ag_printf("musicgen: %d s; sound %u ms (%u%% of real time, worst turn %u%%), %u bars composed in %u ms, worst %u ms\n",
                  turns * CHUNK / MG_RATE, (unsigned)(render / 1000), (unsigned)(render / (uint32_t)turns * 100 / chunk_us()), (unsigned)(s_worst * 100 / chunk_us()),
                  (unsigned)bars, (unsigned)(compose / 1000), (unsigned)(worst / 1000));
        return leave(0);
    }

    ag_gfxinfo_t info;
    int          screen = ag_gfx_acquire(&info) == AG_OK;
    if (screen && (info.width < MG_W || info.height < MG_H)) { ag_gfx_release(); screen = 0; }
    if (!screen) { ag_printf("musicgen: no 320x240 display - playing without one, Q quits\n"); playing = 1; }

    s_run = 1;
    ag_thread_t mate = 0;
    if (PIECES > 1 && s_level && fast) {
        s_go = ag_sem_create(0, 1);
        if (s_go) mate = ag_thread_create(help_thread, NULL, "mgmate", 6 * 1024, 5, AG_THREAD_APP_CORE);
        if (mate) { mg_synth_pair(s); mg_breath = breathe; }
        else s_go = 0;
    }
    if (!mate && s_level) { s_voices = 22; mg_synth_limit(s, 22); }
    /* 5: anything higher is a driver to the kernel, with 20 ms of every 100, and
     * goes below everybody for the rest once it has used them (argon/budget.h) */
    const ag_thread_t th = ag_thread_create(sound_thread, (void *)(intptr_t)s_voices, "mgsound", 6 * 1024, 5, AG_THREAD_SYS_CORE);
    if (!th) { ag_printf("musicgen: no memory for the sound thread\n"); return leave(1); }
    mg_player_prepare(&s_p);
    if (playing) mg_player_start(&s_p);

    const uint32_t t0 = ag_millis();
    int            quit = 0;
    uint32_t       slow = 0, turns = 0, spent = 0; /* how long a touch can wait */
    uint32_t       compose = 0, last = t0, looked = t0, told = t0, was = 0;
    while (!quit) {
        ag_event_t ev;
        int        mx = -1, my = 0;
        ag_heartbeat();
        for (uint32_t wait = s_ui.nd ? 0 : s_p.playing ? 8 : 40; ag_poll_event(&ev, wait); wait = 0) {
            if (ev.type != AG_EV_POINTER_MOVE && mx >= 0) { mg_ui_move(&s_ui, mx, my); mx = -1; }
            switch (ev.type) {
            case AG_EV_QUIT: quit = 1; break;
            case AG_EV_FOCUS_GAINED:
                if (screen) (void)ag_gfx_acquire(&info);
                mg_ui_all(&s_ui);
                break;
            case AG_EV_KEY_DOWN: quit |= mg_ui_key(&s_ui, ev.key.keycode, ev.key.repeat); break;
            case AG_EV_POINTER_DOWN: mg_ui_down(&s_ui, ev.ptr.x, ev.ptr.y); break;
            case AG_EV_POINTER_MOVE: mx = ev.ptr.x; my = ev.ptr.y; break; /* only the last one matters */
            case AG_EV_POINTER_UP: mg_ui_up(&s_ui); break;
            default: break;
            }
            if (quit) break;
        }
        const ag_time_t t1 = s_since = ag_micros();
        if (mx >= 0) mg_ui_move(&s_ui, mx, my);
        {
            const ag_time_t t2 = ag_micros();
            (void)mg_player_step(&s_p);
            const uint32_t us = (uint32_t)(ag_micros() - t2);
            if (us > compose) compose = us;
        }
        if (v[8] && ag_millis() - last > (uint32_t)v[8] * 1000u) { /* through the places, and into the next style */
            mg_set *t = &s_p.set;
            last = ag_millis();
            ag_printf("musicgen: %u s, load %d%%, worst turn %u%%, voices %d, %d tones, %u KB free\n", (unsigned)((last - t0) / 1000), s_load / 16, (unsigned)(s_worst * 100 / chunk_us()), s_voices, live ? mg_live_count(live, NULL) : 0, internal_free() / 1024);
            s_worst = 0;
            if (v[9] > 0 && t->sub + v[9] < mg_styles[t->style].nsub) mg_ui_go(&s_ui, t->style, t->sub + v[9]);
            else mg_ui_go(&s_ui, (t->style + 1) % MG_NSTYLES, 0);
            if (v[3] >= 0) t->intensity = (float)lim(v[3], 0, 100) / 100;
            mg_player_start(&s_p); mg_ui_all(&s_ui);
        } else if (!v[8] && ag_millis() - looked > 500) { looked = ag_millis(); keep(0); }
        if (v[10] && ag_millis() - told > (uint32_t)v[10] * 1000u) { /* how it keeps up, for whoever works on the sound */
            const uint32_t cut = mg_synth_cut(s);
            told = ag_millis();
            ag_printf("mg %u: load %d%% (%d) worst %u%% late %u ms, voices %d of %d, cut %u\n", (unsigned)((told - t0) / 1000), s_load / 16, s_whole / 16, (unsigned)(s_worst * 100 / chunk_us()), (unsigned)(s_deepest / 1000), mg_synth_active(s), s_voices, (unsigned)(cut - was));
            s_worst = 0; s_deepest = 0; was = cut;
        }
        s_ui.load = s_load / 16;
        mg_ui_tick(&s_ui, ag_millis());
        mg_rect r;
        if (screen && ag_focused()) { if (mg_ui_take(&s_ui, &r)) present(r); }
        else while (mg_ui_take(&s_ui, &r)) { }
        const uint32_t took = (uint32_t)(ag_micros() - t1);
        if (took > slow) slow = took;
        spent += took / 16; turns++;
        if (v[6] && ag_millis() - t0 > (uint32_t)v[6] * 1000u) quit = 1;
    }

    mg_player_stop(&s_p);
    for (int i = 0; i < 60 && mg_synth_faded(s) > .01f; i++) { (void)mg_player_step(&s_p); ag_delay(10); }
    s_run = 0;
    (void)ag_thread_join(th, 1000);
    if (mate) (void)ag_thread_join(mate, 1000);
    if (v[10]) {
        int       no;
        const int n = mg_synth_songs(s, &no);
        ag_printf("musicgen: sung %d notes, missed %d\n", n, no);
    }
    ag_printf("musicgen: load %d%%, worst turn %u%%, behind %u ms at most, voices %d; screen %u ms a turn, worst %u ms\n", s_load / 16, (unsigned)(s_worst * 100 / chunk_us()), (unsigned)(s_deepest / 1000), s_voices, (unsigned)(turns ? spent / turns * 16 / 1000 : 0), (unsigned)(slow / 1000));
    { ag_meminfo_t m; ag_meminfo(&m); ag_printf("musicgen: %u KB of the arena not used, %u KB of internal memory free\n", (unsigned)(m.arena_free / 1024), (unsigned)(m.fast_free / 1024)); }
    ag_printf("musicgen: composing took %u ms at worst; loudest %d%% of full scale\n", (unsigned)(compose / 1000), s_loudest * 100 / 32767);
    ag_pcm_close(&s_out);
    if (!v[8]) { if (touched()) save(); keep(1); }
    if (screen) ag_gfx_release();
    return leave(0);
}
