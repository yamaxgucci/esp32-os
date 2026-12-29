/*
 * QUILT's engine - songs made of scenes, and what plays them.
 *
 * A song is a table: tracks one way, scenes the other, and in a cell the number
 * of a clip.  A clip is a loop of its own length: notes, up to four lanes of a
 * knob's movement, and on an audio track pieces of WAV files.  A scene lasts as
 * long as its longest clip; shorter ones go round inside it.
 *
 * Nothing here knows of a screen, a file system or a thread.  Who owns what:
 *
 *   the owner's thread   edits the song (dw_song.c), between lock and unlock
 *   the sound thread     dw_render(); reads the song, owns everything in `dw`
 *   a helper, if any     dw_help(), takes tracks off the sound thread's hands
 *   the disk's thread    dw_stream_fill(), brings audio from files
 *
 * and they talk through rings: dw_send (to the sound), dw_midi_get and
 * dw_rec_get (from it).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef DW_H
#define DW_H

#include <stddef.h>
#include <stdint.h>

/* ---- sizes --------------------------------------------------------------- */

#define DW_PPQ 96 /* ticks a quarter; a sixteenth is 24 */
#define DW_STEP 24
#define DW_B 64   /* frames a block: envelopes and knobs move once in it */

#ifdef DW_SMALL /* a chip with no memory outside; built and measured, not used yet */
#define DW_TRACKS 4
#define DW_SCENES 12
#define DW_CLIPS 20
#define DW_NOTES 64
#define DW_LANES 1
#define DW_STEPS 64
#define DW_REGS 1
#define DW_FILES 4
#define DW_VOICES 10
#define DW_SPARE 2
#define DW_UNDO 3
#define DW_HEADS 1
#define DW_ZONES 24
#define DW_CHUNK 128
#define DW_RATE 22050
#else
#define DW_TRACKS 8
#define DW_SCENES 32
#define DW_CLIPS 128
#define DW_NOTES 256
#define DW_LANES 4
#define DW_STEPS 256
#define DW_REGS 8
#define DW_FILES 32
#define DW_VOICES 28
#define DW_SPARE 6 /* of them, for the ends of those cut short */
#define DW_UNDO 16
#define DW_HEADS 24
#define DW_ZONES 48
#define DW_CHUNK 256
#define DW_RATE 44100
#endif
#define DW_MAXLEN (DW_STEPS * DW_STEP) /* the longest clip, ticks */
#define DW_BLOCKS (DW_CHUNK / DW_B)
#define DW_HEAD 16384 /* frames of a piece's beginning that are kept in memory */
#define DW_NAME 24 /* bytes: a Russian letter is two */
#define DW_PATH 48

/* ---- the numbers of a track: 0..127, as a MIDI knob ----------------------- */

enum {
    DP_VOL, DP_PAN, DP_DLY, DP_REV, DP_FX, DP_FXA, DP_FXB, DP_MONO_, /* every kind */
    DP_W1, DP_OCT, DP_PW, DP_W2, DP_SEMI, DP_FINE, DP_MIX, DP_SUB, DP_NOISE,
    DP_FTYPE, DP_CUT, DP_RES, DP_FENV, DP_KEYT, DP_DRV,
    DP_FA, DP_FD, DP_FS, DP_FR, DP_AA, DP_AD, DP_AS, DP_AR,
    DP_LRATE, DP_LWAVE, DP_LPIT, DP_LCUT, DP_LPW,
    DP_GLIDE, DP_MODE, DP_VELA, DP_VELF,
    DP_N
};
/* on a MIDI track the same places hold eight controllers: values, 255 not
 * sent, and their numbers */
#define DP_CCV 8
#define DP_CCN 16
#define DP_KNOBS 8

enum { DG_VOL, DG_DTIME, DG_DFB, DG_DTONE, DG_RSIZE, DG_RDAMP, DG_PUSH, DG_CLICK, DG_N };

enum { DK_VA, DK_PCM, DK_AUDIO, DK_MIDI, DK_KINDS };
enum { DF_NONE, DF_DRIVE, DF_CRUSH, DF_CHORUS, DF_EQ, DF_COMP, DF_CHOP, DF_PUMP, DF_N };

/* what a knob is: for the screen, for a file and for the factory */
typedef struct {
    uint8_t     id, kinds;    /* a bit a kind it is there for */
    uint8_t     def, max;     /* max < 127: a choice of max + 1 */
    uint8_t     mid;          /* 1: nothing at 64 */
    const char *ru, *en;
    const char *list;         /* the choices, '|' between them */
} dw_pinfo;
extern const dw_pinfo dw_pinfos[];
extern const int      dw_npinfos;
const dw_pinfo *dw_pinfo_of(int kind, int id); /* NULL: this kind has none */
extern const dw_pinfo dw_ginfos[DG_N];

/* ---- a song --------------------------------------------------------------- */

typedef struct {
    uint16_t at, len;
    uint8_t  key, vel; /* the top bit of vel: just played by hand, not again this time */
} dw_note;

typedef struct { /* a piece of a WAV in a clip */
    uint16_t at, len;   /* ticks; len 0: to the end of the file */
    uint32_t from;      /* the first frame of the file */
    uint8_t  file, gain; /* gain: 100 as it is */
    uint8_t  loop, pad;
} dw_region;

#define DW_HOLD 255 /* in a lane: nothing said, the last value stays */

typedef struct {
    uint8_t   used, nreg;
    uint16_t  n, len;
    uint8_t   lane_of[DW_LANES]; /* which knob (a MIDI track: which controller, 128 the bend); 255 none */
    dw_note   note[DW_NOTES];    /* by `at`, then by key */
    dw_region reg[DW_REGS];
    uint8_t   lane[DW_LANES][DW_STEPS];
} dw_clip;

typedef struct {
    uint8_t kind, mute, solo, preset; /* preset: 255 none of ours */
    char    name[DW_NAME];
    uint8_t p[DP_N];
    char    inst[DW_PATH];            /* PCM: a file, or "*3": the factory's third */
    uint8_t chan, prog, delay, pad;   /* MIDI: channel 0..15; 255 no program; ms */
    char    out[16];                  /* MIDI: who plays it, "" all programs */
} dw_track;

typedef struct { uint8_t rep, bars; char name[8]; } dw_scene; /* bars 0: as long as its clips */

typedef struct {
    char     name[24];
    uint16_t tempo;     /* tenths of a beat a minute */
    uint8_t  num, den;  /* 4 4 */
    uint8_t  swing;     /* 0..100: how far to half a sixteenth every second one is late; 66 is triplets */
    uint8_t  loop;      /* the song goes round */
    uint8_t  ntr, nsc, turn; /* turn: where a free clip is looked for next */
    uint8_t  g[DG_N];
    dw_track tr[DW_TRACKS];
    dw_scene sc[DW_SCENES];
    uint8_t  cell[DW_SCENES][DW_TRACKS]; /* a clip's number, 255 none */
    char     file[DW_FILES][DW_PATH];    /* WAVs of the audio tracks */
    dw_clip  clip[DW_CLIPS];
} dw_song;
#define DW_NONE 255

/* ---- editing (dw_song.c) -------------------------------------------------- */

typedef struct { /* what was before a change */
    uint8_t  clip, nsc, live;
    dw_scene sc[DW_SCENES];
    uint8_t  cell[DW_SCENES][DW_TRACKS];
    dw_clip  c;
} dw_past;
typedef struct {
    dw_past p[DW_UNDO];
    int     n, at; /* kept, and how many are in force: the rest can be done again */
    dw_past now;
} dw_undo;

void dw_song_new(dw_song *s);
void dw_track_init(dw_song *s, int t, int kind);
int  dw_bar(const dw_song *s);                    /* ticks */
int  dw_scene_len(const dw_song *s, int sc);      /* ticks, whole bars */
int  dw_scene_empty(const dw_song *s, int sc);
int  dw_clip_new(dw_song *s, int sc, int t, int len); /* its number; -1 no more */
int  dw_clip_next(const dw_song *s);               /* the number the next new one will have */
void dw_clip_kill(dw_song *s, int sc, int t);
int  dw_clip_copy(dw_song *s, int sc0, int t0, int sc1, int t1); /* a copy of its own */
int  dw_note_add(dw_song *s, dw_clip *c, int at, int len, int key, int vel); /* where it stands now; -1 full */
void dw_note_del(dw_clip *c, int i);
int  dw_note_move(dw_clip *c, int i, int at, int key); /* where it stands now */
int  dw_note_find(const dw_clip *c, int at, int key);  /* the note that lies over that place; -1 */
void dw_clip_len(dw_clip *c, int len);            /* longer: what it held is repeated */
void dw_quantize(dw_clip *c, int grid, int percent);
void dw_transpose(dw_clip *c, int by);
int  dw_lane_of(dw_clip *c, int what, int make);  /* the lane of a knob; -1 */
void dw_lane_set(dw_clip *c, int lane, int step, int v);
int  dw_file_of(dw_song *s, const char *path);    /* its number in the table; -1 no more */
int  dw_scene_ins(dw_song *s, int at);
void dw_scene_del(dw_song *s, int at);
void dw_scene_dup(dw_song *s, int at);
void dw_track_del(dw_song *s, int t);
int  dw_song_ok(dw_song *s);                      /* mends what a file may have got wrong; 0: it was whole */

void dw_mark(dw_undo *u, const dw_song *s, int clip); /* before a change; clip 255: only the table */
int  dw_undo_step(dw_undo *u, dw_song *s, int forward); /* 1: done; then the song is another */

/* ---- instruments of recordings --------------------------------------------- */

enum { DZ_ONCE = 1, DZ_LOOP = 2 }; /* once: a key let go does not end it */
typedef struct {
    const int16_t *d;
    uint32_t n, l0, l1;  /* frames; the loop */
    float    ratio;      /* its rate by ours, tuning and all, for the key `root` */
    float    gain, pan;  /* pan -1..1 */
    uint8_t  lo, hi, vlo, vhi, root, flags, group, off_by;
    uint16_t rel;        /* ms, 0 as the knob says */
} dw_zone;
typedef struct { int n, drums; dw_zone z[DW_ZONES]; } dw_inst;

/* ---- audio from files ------------------------------------------------------ */

typedef struct { int32_t (*read)(void *arg, uint32_t at, void *to, int32_t n); void *arg; } dw_src;
typedef struct { uint32_t at, frames, rate; uint8_t ch, bits, flt, ok; } dw_wav;
int      dw_wav_open(dw_wav *w, const dw_src *f);
/* `n` frames from `from` as 16 bits, 1 or 2 sides; tmp of tmpn bytes; frames got */
int32_t  dw_wav_read(const dw_wav *w, const dw_src *f, uint32_t from, int16_t *to, int32_t n, int sides, uint8_t *tmp, int32_t tmpn);
void     dw_wav_head(uint8_t h[44], uint32_t frames, uint32_t rate, int ch);

typedef struct { int16_t *d; uint32_t from, n; volatile uint8_t ok; uint8_t file, used; } dw_head;

/* The sound asks by raising `gen`; the disk answers with what it has. */
typedef struct {
    int16_t *ring; uint32_t cap;          /* frames of two sides, a power of two */
    volatile uint32_t gen, file, from;    /* by the sound */
    volatile uint32_t read_to;            /*   "          */
    volatile uint32_t have, filled;       /* by the disk: for which gen, up to which frame */
    uint32_t file_, asked;
} dw_stream;

/* ---- what plays ------------------------------------------------------------- */

typedef struct {
    uint8_t  on, tr, key, vel;   /* on: 0 free, 1 kept for a note, 2 sounds, 3 let go, 4 cut short */
    uint8_t  kind, fst, ast, flags, group, off_by;
    int16_t  wait;               /* frames before it begins */
    uint32_t age;
    float    ae, fe, k, kt;      /* envelopes; the key now and where it goes */
    float    ph[4], lfo, lsh, nz;
    float    z[4], g, last;      /* the filter; loudness of the last block */
    const dw_zone *zn;
    uint32_t pos, frac;
    uint32_t rnd;
    float    gain, pan, rel;
} dw_voice;

#define DV_CUT 0x40  /* it is on its way out for another */
#define DV_SHORT 0x80 /* let go in the block it began in */
typedef struct { uint16_t off; uint8_t what, a, b, v; } dw_ev;
enum { DE_OFF = 1, DE_KEY, DE_CUT, DE_REG, DE_REGOFF };
#define DW_EVS 48

typedef struct {
    int      on, loop;           /* on: 1 plays, 2 is on its way out */
    uint32_t file, from, pos, frac; /* frames of the file */
    int32_t  wait, left;         /* frames of ours before it begins and after */
    float    g, gt;
    const dw_head *head;
} dw_player;

typedef struct {
    dw_ev    ev[DW_EVS]; int nev;
    struct { uint32_t end; uint8_t key, on; } held[16];  /* what the song holds, to when */
    uint32_t base;                                       /* where its clip began its present round, ticks of the scene */
    uint16_t ni; int16_t step; uint32_t regs;
    uint8_t  clip, nrq;
    dw_region rq[2]; int32_t rleft[2];                   /* pieces to be begun in this chunk */
    uint8_t  p[DP_N];                                    /* as they are now, with what the lanes say */
    uint8_t  ov[DW_LANES], ovp[DW_LANES];
    float    cut, res, pw, mix;                          /* these glide */
    uint8_t  stack[8], nstack; int8_t mono;              /* keys held of a one-voice sound; its voice */
    const dw_inst *volatile inst;
    dw_player pl[2]; int cur; dw_stream *st[2];          /* a stream each, so that one can end while the next begins */
    float    gl, gr, gd, gs, wl, wr, bend, wheel;        /* loudness now, and wanted by the chunk's end */
    float    fz[8]; uint32_t fpos; float fph, fenv; int16_t *line;
    float    peak; int tail;
    uint8_t  sent[DP_N];                                 /* MIDI: what the other end has been told */
} dw_tstate;

typedef struct { uint32_t frame; uint8_t tr, st, d1, d2; } dw_midi; /* tr 255: everyone (the clock) */
typedef struct { uint8_t what, tr, clip, key, vel; uint16_t at, len; } dw_rec; /* what: 0 a note, 1 a knob (key, vel) */

typedef struct {
    float l[DW_CHUNK], r[DW_CHUNK], d[DW_CHUNK], s[DW_CHUNK]; /* the sum, and what goes to the echo and the room */
    float tl[DW_CHUNK], tr[DW_CHUNK], x[DW_B], y[DW_B];
} dw_lane;

enum { DC_PLAY = 1, DC_STOP, DC_SCENE, DC_NOTE, DC_BEND, DC_WHEEL, DC_PEDAL, DC_QUIET, DC_CUT, DC_KNOB, DC_TELL };
typedef struct { uint8_t what, a, b, c; } dw_cmd;
#define DW_RING 64

typedef struct dw {
    dw_song *s;
    uint32_t rate; float per; /* 1 / rate */
    void   (*lock)(void *, int); void *lock_arg;

    /* where it is */
    volatile int playing, song, scene, next, rep, over; /* over: the song came to its end by itself */
    volatile int atbar;             /* a scene asked for begins at the next bar, not at the end of this one */
    uint64_t pos, inc;              /* ticks of the scene, 32.32 */
    uint32_t tick0;                 /* where the chunk began */
    uint32_t seen, len;             /* in 1/256 of a tick: what has been played up to; the scene's length in ticks */
    uint32_t bar;
    int      count;                 /* ticks of counting in that are left */
    volatile uint32_t frame;        /* frames rendered */
    volatile uint32_t tick;         /* for the screen */
    int      clock;                 /* MIDI clock wanted */
    volatile int rec, live;         /* recording; the track the hands play */
    int      late;                  /* frames between a note played here and heard: what is recorded is put back by it */
    int      click; float clph, clenv, clinc;

    struct { volatile dw_cmd c[DW_RING]; volatile uint32_t wr, rd; } in[2];
    dw_midi  mq[128]; volatile uint32_t mwr, mrd, mlost;
    dw_rec   rq[64]; volatile uint32_t rwr, rrd;
    struct { uint8_t key, tr, clip, vel, on; uint16_t at; uint32_t began; } down[12]; uint32_t round; /* ticks of the scenes before this one */
    uint8_t  marked;
    uint8_t  pedal, pedalled[16], held[16]; /* by the hands: a bit a key */

    dw_voice  v[DW_VOICES];
    dw_tstate t[DW_TRACKS];
    uint32_t  age;
    volatile int thin; /* 0 all of it .. 4: what the sound does without, that those who play beside it have time too: voices, from 3 the room */
    float    rmix;     /* the room fades out and in, 1 all of it */
    volatile int limit, sounding; volatile uint32_t dropped; /* notes there was no voice for */

    /* two at once */
    dw_lane  lane[2];
    volatile uint32_t *two; /* [0] which track is next, [1] is the helper wanted (1), at work (2) */
    uint32_t two_own[2]; int pair;
    uint32_t (*now)(void);           /* a clock that counts cycles, or NULL; then: */
    uint32_t cost[DW_TRACKS];        /* of each track, smoothed: the dearest are begun first, so that two cores end together */
    uint32_t spent[4];               /* the notes, the tracks, waiting for the helper, what comes after; smoothed */
    uint8_t  order[DW_TRACKS];
    void   (*wake)(void *), (*rest)(void); void *wake_arg;

    /* after the tracks */
    int16_t *dl; uint32_t dcap, dpos; float dlen, dz[2], dhp[2];
    int16_t *rl; uint32_t rlen[12], rpos[12]; float rz[8], rg[8], rin, rhp, rol, ror, rph; int rwas; /* the room: four that blur, eight that ring */
    float    lim[2][DW_B]; float lg, lneed, vol, still[2];
    volatile float peak[2]; volatile float gr; /* how much the limiter takes off, 1 nothing */

    dw_head *head; int nhead;
    uint32_t fstep[DW_FILES], fend[DW_FILES]; uint8_t fch[DW_FILES]; /* the files: frames of theirs to one of ours, 16.16, 0 no such file; length; sides in memory */
    volatile uint32_t starved; /* frames of audio the disk was late with */
} dw;

size_t dw_slow_size(uint32_t rate); /* ordinary memory for the echo and the effects of tracks */
size_t dw_room_size(void);          /* for the room: fast memory if there is some */
void   dw_init(dw *d, dw_song *s, uint32_t rate, void *slow, void *room);
void   dw_pair(dw *d, void (*wake)(void *), void *arg, void (*rest)(void), uint32_t *two); /* two words in fast memory: atomics do not work outside it */
void   dw_render(dw *d, int16_t *out);  /* DW_CHUNK frames of two sides */
void   dw_help(dw *d);
int    dw_send(dw *d, int ring, int what, int a, int b, int c); /* 0: the ring is full */
int    dw_midi_get(dw *d, dw_midi *m);
int    dw_rec_get(dw *d, dw_rec *r);
/* What was played by hand, into the song; the owner's thread, often.  1: something changed. */
int    dw_rec_take(dw *d, dw_undo *u, int grid);
void   dw_forget(dw *d); /* the song is another one: nothing remembered of the old; the sound stands still */

/* by the disk's thread: what may be read next, and that it was */
int    dw_stream_wants(dw_stream *s, uint32_t *file, uint32_t *from, uint32_t *n, int16_t **to);
void   dw_stream_got(dw_stream *s, uint32_t n);

/* ---- inside ------------------------------------------------------------------ */

void  dwi_seq(dw *d);                      /* dw_seq.c: a chunk's events */
void  dwi_track(dw *d, int t, dw_lane *l); /* dw_play.c */
void  dwi_va(dw *d, dw_tstate *t, dw_voice *v, float *o, int n);
void  dwi_pcm(dw *d, dw_tstate *t, dw_voice *v, float *o, int n);
void  dwi_after(dw *d, int16_t *out);      /* dw_fx.c: echo, room, limiter */

/* ---- the factory (dw_make.c, dw_factory.c) ------------------------------------ */

typedef struct { const char *ru, *en; uint8_t kind, cat; const uint8_t *p; const char *inst; } dw_preset;
extern const dw_preset dw_presets[];
extern const int       dw_npresets;
void dw_preset_put(dw_song *s, int t, int preset, int en);

#define DW_FACTORY 6 /* kit one, kit two, keys, bass, choir, bells */
extern const char *const dw_factory_ru[DW_FACTORY], *const dw_factory_en[DW_FACTORY];
uint32_t dw_factory_frames(int which);  /* room for it, 16 bits each */
void     dw_factory_make(int which, dw_inst *in, int16_t *mem, uint32_t rate); /* takes a part of a second on the chip */

#define DW_DEMOS 3
extern const char *const dw_demo_ru[DW_DEMOS], *const dw_demo_en[DW_DEMOS];
void     dw_demo(dw_song *s, int which);   /* the WAV of its audio track: dw_demo_wav */
#define DW_DEMO_WAV "A:\\QUILT\\AIR.WAV"
uint32_t dw_demo_wav(int16_t *to, uint32_t from, uint32_t n); /* 22 050 Hz, one side; frames, 0 past the end */

/* ---- files (dw_file.c, dw_smf.c, dw_sfz.c) -------------------------------------- */

typedef struct { int (*put)(void *arg, const void *b, int n); void *arg; } dw_sink; /* 0: could not */
int dw_song_write(const dw_song *s, const dw_sink *k);
/* 1 read; 0 not one of ours; -1 cut short or spoiled.  s is a song either way. */
int dw_song_read(dw_song *s, const dw_src *f);

int dw_smf_write(const dw_song *s, const dw_sink *k); /* the song from its first scene to the last */
typedef struct { int notes, lost, bars, tempos; } dw_smf_told;
int dw_smf_read(dw_song *s, const dw_src *f, uint32_t size, dw_smf_told *t); /* 1 read */

typedef struct { /* one <region> of an .SFZ */
    char    sample[DW_PATH * 2];
    int     lo, hi, vlo, vhi, root, tune, transpose, loop, group, off_by, once;
    int32_t l0, l1, offset, end;
    float   volume, pan, release;
} dw_sfz;
/* calls `one` for each region; how many */
int dw_sfz_read(const dw_src *f, void (*one)(void *arg, const dw_sfz *z), void *arg);

#endif /* DW_H */
