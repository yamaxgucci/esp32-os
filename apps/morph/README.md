# MORPH

A wavetable synthesizer for a 320x240 screen: fingers, a mouse, a computer
keyboard, MIDI.  This directory is the program; what makes the sound is
[`apps/common/wt`](../common/wt/README.md), which knows nothing of the system.

```
morph                          the program, as it was left
morph NAME.MPH                 with that sound
morph preset=N                 with one of the factory, from 1
morph demo                     it plays a phrase by itself
morph OUT.WAV sec=8 preset=N   no screen: a phrase into a file, and what it cost
morph bench                    no screen: percent of a core for a voice, by kinds of sound
  ahead=N   milliseconds of sound kept ready (23)       rate=N    44100
  en | ru   quit=SEC   log=SEC                          pcm0 | pcmmix | pcmnull
```

For people: [docs/user/10-morph.md](../../docs/user/10-morph.md) (in Russian).

## Files

| | |
|---|---|
| `morph.c` | threads, sound output, MIDI, files, making tables |
| `morph_ui.[ch]` | the screen; knows no system, paints into a band of pixels |
| `host/shot.c` | on a computer: every page into a picture; `fuzz N SEED` random touches |
| `host/level.c` | on a computer: how loud each factory sound is, and into WAV files |
| `check.ps1`, `check.py` | `argon morphtest`: in the emulator, every page photographed through the mouse, sound recorded and measured |

It uses the letters of MUSICGEN (`apps/musicgen/mg_font.c`).

## Threads

| | core | |
|---|---|---|
| sound | system | owns the engine; 256 frames a turn |
| mate | application | half of the voices of every block |
| MIDI | application | `/dev/midi`, or `/dev/midivirt` on an older system |
| the first one | application | screen, fingers, files, tables |

A key goes to the sound thread through a ring, one for each side that plays, so
there are no locks and no atomics (on the S3 those do not work in external
memory).  Numbers of a patch are simply written; the engine reads each once a
block.  A table is made in a third buffer while the old one still sounds, two
frames at a time with a look at the fingers in between, and is then exchanged.

When a turn takes too long the number of voices is brought down until it fits,
and goes up again by one at a time.

## Memory

3 MB of external memory: up to three tables of 16.4 KB a frame, a recording of
up to 512K samples, delays of the effects.  Of internal memory: the engine and
up to 2 x 48 KB for the frames that sound now, leaving 40 KB to others.  It
works with none of it, slower.  A board without external memory cannot run it.
