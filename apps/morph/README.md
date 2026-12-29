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

## In a browser

`python apps/morph/web/build.py [OUT.html]` makes one page that needs nothing
else: the same engine and the same screen as WebAssembly, with the mouse, keys,
a MIDI keyboard and WAV files dropped on it. It is for listening and for trying
the screen. How fast a board is it does not tell, and voices are never taken
away there. Sounds that are saved stay in that browser.

## Threads

| | core | |
|---|---|---|
| sound | system | owns the engine; 256 frames a turn; the effects of the block before, and voices when it has time left |
| mate | application | voices, at the same time |
| maker | application | tables; below all the others, or a heavy sound broke off for 40 ms while one was made |
| main | application | screen, fingers, files; below the sound of every program |
| the first one | application | `/dev/midi`, or `/dev/midivirt` on an older system |

A key goes to the sound thread through a ring, one for each side that plays, so
there are no locks and no atomics (on the S3 those do not work in external
memory).  Numbers of a patch are simply written; the engine reads each once a
block.  A table is made in a third buffer while the old one still sounds, and is then
exchanged; whatever the person asks for meanwhile stops the making.

When a turn takes too long the number of voices is brought down until it fits,
and goes up again by one at a time.

## What it costs

ESP32-S3 at 240 MHz, 44.1 kHz, `morph bench` on the S3-CAM board (28 December
2026): percent of **one** core.  The program has two, less the screen.

| | nothing sounds | each voice | voices in 85 % of one core |
|---|---|---|---|
| a table, no filter | 6.5 | 3.7 | 21 |
| a table and a filter | 6.4 | 5.5 | 14 |
| two tables, two filters | 6.4 | 8.8 | 8 |
| 7 wide, a filter | 6.5 | 10.7 | 7 |
| two, each 7 wide | 6.5 | 15.5 | 5 |
| a filter and the room | 43 | 5.5 | 7 |
| factory sounds | 6.5 - 57 | 3.7 - 22.3 | |

Next to one another on two cores everything costs a fifth to a third more than
that: both wait for the same memory outside the chip.

What made it quicker on 29 December, for the next who looks: a room whose lines
are in 16 bits with a step that follows its loudness (the traffic with that
memory is what a room waits for; against 32 bits the difference is 60 dB under
the tail), its code in the memory of the chip, saws of one loudness added three
at a time in whole numbers, both sides of a filter in one loop, and the 150
knobs looked at only when one has moved.

### Is the sound whole

`log=5` says how much of the time was given to the output in sound: it must be
100 %.  "0 ms late" alone proves nothing, it is measured by the program's own
clock.  What a USB card really got is in the command `usb`: *ran dry* must not
grow while MORPH plays.

On the S3-CAM with a USB card at 44.1 kHz all 33 sounds, 7 s of the demo each: 0 gaps, at most 81 % of a turn (29 December 2026).
### When it is too much

First the notes that were let go of already are faded out, then the unisons get
thinner - 7 saws, 5, 3, the middle and the outermost stay, so it is as wide as
it was - and only then a note is taken away.  The saws come back when there is
time for them.  Before, notes were taken at once and one after another for the
same delay, and a chord of Titan came down to one note.  `log=1` shows voices,
their limit and the saws.

The mixer keeps the rate of whoever opened it first, and MORPH takes what it is
given.  Beside a program that plays at 22050 it plays at 22050 as well, at half
the load - so the line with the rate at the start is to be read before the
numbers are.  Those of 28 December were most likely taken so: Titan took 58 %
then, and today it takes 51 % at 22050 and over 80 % at 44100.

### How it compares

Measured on a computer, not on a board (28 December 2026).

*Super saw.* Seven saws, one note, 13 s, detune 40 %. How much the loudness of
a band repeats itself later (1 is an exact repeat) at 0.2-0.9, 1-3.5, 4-12 kHz:

| | low | middle | high |
|---|---|---|---|
| voices an even step apart (as it was) | 0.99 | 0.83 | 0.30 |
| the steps of the JP-8000 (as it is) | 0.69 | 0.35 | 0.24 |
| a model of the JP-8000 (Szabo, 2010) | 0.68 | 0.35 | 0.23 |

*The room.* One click into it, size 60 %, against noise that dies away, which
is what a perfect tail is. Density is 1 when no single echo is heard; `repeats`
is how much of the tail comes round again, the metal in it:

| | density after 40, 80, 150 ms | repeats | single tones above the rest | one note against another |
|---|---|---|---|---|
| as it was | 0.11, 0.48, 0.95 | 0.56 | 14 dB | up to 8 dB louder or softer |
| as it is | 0.74, 0.91, 1.09 | 0.11 | 10-12 dB | mostly 1-2 dB, single ones 3-5 |
| noise | 1 | 0.03 | 9 dB | |

*Bass.* Four notes of Moog basses (free samples of MusicRadar, not kept here)
were given to a search that turned MORPH's knobs. The spectrum over time, 25 Hz
to 12 kHz, came within 2.2-3.5 dB on average. Resonance at full takes 4 dB from
the lows of the ladder filter, and nothing from the 12 and 24 dB ones.

## A plain ESP32 without external memory

`MORPH32.AXE` is the same program built with `WT_SMALL` for the CYD: put it on
the card as `A:\APPS\MORPH.AXE`.

| | MORPH | MORPH32 |
|---|---|---|
| rate, sides | 44.1 kHz, two | 22 kHz, one (it has one speaker) |
| voices | 16 | 6 |
| a frame of a table | 2048 points, 512 harmonics | 512 points, 128 harmonics |
| frames | up to 64 | up to 8 as memory allows: on the CYD 3-5 for one oscillator, 2-3 each for two |
| echo | 2 s | .37 s; a longer one is halved until it fits, so it stays in time |
| room | 330 KB | 20 KB, rings a little: repeats .33 against .11 |
| a recording as noise | 512K samples | 6000 samples at most |
| filters of the comb kind | every voice | four at once, the rest are low-pass |

The numbers of a sound are the same, so files go from one to the other.  The 33
factory sounds have the same spectrum within a few dB, some are 2-5 dB louder.

Measured on the CYD, 28 December 2026: all 33 sounds play into the speaker with
no turn late, 10-49 % of the time of a core, four or five notes at once; turning
the pages meanwhile adds some 10 %.  Not measured: the touch.

It does not fit by much.  The CYD has 143 KB free for bytes, in pieces, and 154
with the card let go; 27 KB more can only be reached in whole words and are for
code (`mem` counts them as internal, `ag_meminfo` as fast).  So:

- the room lies in the memory of code (`WT_WORDS` in `wt.h`), and its lines are
  read and written by the word.  It wants 20 KB there beside the 7 KB of
  `wt_osc.c`: 300 bytes more of hot code and it does not fit;
- a table is worked out in the line of the echo (`wt_borrow`), which is silent
  for that long, as the oscillator is;
- the sound goes to `pcm0` past the mixer, that wants 12 KB;
- the card is let go while it runs, and mounted after all is given back: until
  then sounds and WAVs come from C: only;
- the file manager must not stay under it.  `C:\FM.AXE` of November leaves by
  itself; an older one stays, and then MORPH says that there is not enough memory.

`argon morphcyd` starts it on an emulated ESP32: that has 60 KB more, so it does
not show whether it fits a board.  `host-tests/test_wt_small.c` holds the engine
to its size.

## Memory

3 MB of external memory: up to three tables of 16.4 KB a frame, a recording of
up to 512K samples, delays of the effects.  Of internal memory: the engine (46 KB),
stacks of the threads (19 KB) and up to 2 x 48 KB for the frames that sound now,
as long as 40 KB are free before the threads start.  On the S3-CAM without a
radio 23 KB stay free while it plays.  It
works with none of it, slower.  A board without external memory wants
MORPH32.

## License

PolyForm Noncommercial 1.0.0, see [LICENSE](LICENSE).
