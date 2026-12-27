# The MUSICGEN engine

Music that composes itself: a composer that follows rules, and a synthesizer
for it to play on, for a chip with an FPU and 350 KB to spare.  No samples of
music and no neural network.

**PolyForm Noncommercial 1.0.0** - see [`LICENSE`](LICENSE).  The program built
on it, `apps/musicgen`, is Apache-2.0.

It is the C port of a browser program.  The composer is ported note for note -
the same seed gives the same piece - and `host/compare.mjs` checks that.  The
synthesizer is a smaller one written for this chip, tuned against the browser
version part by part (`host/levels.mjs`, `host/notes.mjs`).

One style passes into another without a silence between them: for about eight
seconds both pieces play, in one key and at one tempo, on a chain of chords
that leads from the old key into the new one, while the parts change hands one
after another (`mg_bridge.c`; `host/bridge.mjs` holds it to the browser
version).

## Using it

`mg_player.h` is the way in.  The caller gives the memory and two threads:

```c
mg_synth_init(s, level, lines);                 /* sizes from mg_synth_size() */
mg_synth_bank(s, inst, live);                   /* live 0: presets only */
mg_player_init(&p, comp, s, events, bank);      /* bank 0: the same */
p.set.style = 4; p.set.seed = 3; p.set.intensity = .6f;
mg_player_start(&p);
/* thread 1, often: */  mg_player_step(&p);     /* composes, a bar or two ahead */
/* thread 2: */         mg_synth_render(s, pcm, 256, 2);   /* 22 050 Hz */
```

`p.set` may be changed at any time.  `MG_SMALL` is the build for a chip without
external memory, `MG_WIDE` the one for a PC.  It calls no library but
`<stddef.h>` and `<stdint.h>`.

## The sound bank

`MUSICGEN.VOX` (`A:\APPS`, `D:\APPS` or `C:\APPS`) is optional and is not in this
repository either: syllables of a voice taken apart into harmonics and breath.
With it, "Voice" in the settings of the lo-fi pieces has the melody sung
(`voice=1` on the command line); it is off to begin with.  `mg_sing.c` puts every
note together a bar or two ahead, in pieces of 48 frames so that the screen keeps
answering, and the synthesizer plays it like a recording.  It takes about 430 KB
of external memory; a board without that (the CYD) has no voice.  `VOX=file`
turns it on in `host/mgwav.c`, `mgdump.c`, `fuzz.c` and `compare.mjs`.

`MUSICGEN.BNK` beside the program is optional and is not in this repository.  It
holds no recordings but measurements - tones with their paths, noise by bands -
and `mg_live.c` plays them as they stand, for any key, straight from flash:
nothing is calculated beforehand and no sound takes memory.  The noise of all
voices is made once, from the sum of their powers.  The two sides of a sound
are kept: its tones differ in phase and level.  Without the file the parts
play presets.  The browser version makes it: `node tools/own.js` and `node tools/bank.js` there.

The instruments of Synthwave, Space and Lo-fi and all drum kits come from it too.
Drums, and our own strokes, are recordings at four bits a sample, because the
measurements blur their first milliseconds; every build plays them.

There are two sizes, and the README of the browser version has the commands:
2 MB for a card (`A:\APPS`), looked for first, and 632 KB of one side for a C: of
one megabyte.  Both have 20 bands of noise: 40 can be read, but in Lo-fi a turn
then falls 24 ms behind and voices go.  The format is MGB4; a program and its
bank go to a board together.

A bank may be made with nothing in it but our own sounds, synthesizer presets
and instruments measured from CC0 recordings (`"free":1` in the settings of
`tools/bank.js`): that is the one to give away.  Any other holds measurements of
somebody else's recordings and is for oneself only.

One sound the engine does not accept (`sound_ok` in `mg_bank.c`: shorter than
8192 frames, for one) and the whole file is refused, and the parts quietly play
presets.  `tools/bankcheck.py` of the browser version applies the same rules.

## Files

| | |
|---|---|
| `mg_theory.c` `mg_compose.c` `mg_vary.c` `mg_styles.c` | the composer; doubles, no libm (`mg_math.c`) |
| `mg_synth.c` | the synthesizer, in the fast arena with `mg_live_run.c`; the two must stay under 32 KB together.  Its inner loops are small functions on purpose: see the note above `ladder` |
| `mg_bridge.c` | the crossing from piece to piece |
| `mg_bank.c` | the file of measured sounds: who plays which |
| `mg_note.c` `mg_va.c` | the synthesizer's work of once a note and once a block, `mg_synth_i.h` between them |
| `mg_live.c` `mg_live_run.c` | plays them: once a sound, and every block |
| `mg_player.c` | bars to events, smoothing, crossings |
| `mg_presets.h` `mg_progs.h` | generated: `host/mktables.mjs` |

`host/` is for a PC: `mgdump` + `compare.mjs` and `bridge.mjs` (notes), `mgwav`
(a WAV), `levels.mjs` and `notes.mjs` (balance), `mktables.mjs` (the generated
tables).  They compare with the browser version, which is not in this repository.
