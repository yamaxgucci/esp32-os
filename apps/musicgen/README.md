# MUSICGEN

Music that composes itself, played and steered on a 320x240 screen.  No
samples and no neural network: a composer that follows rules, and a
synthesizer for it to play on.

This directory is the program: the screen, the settings, the output for sound,
the browser page.  What composes and plays is the engine in
[`apps/common/musicgen`](../common/musicgen/README.md).

## Two licences

The program is **Apache-2.0**, like most of `apps/`.  The engine is **PolyForm
Noncommercial 1.0.0**: free to use, change and share, not to sell.  A built
`MUSICGEN.AXE` holds both, so as a whole it is for noncommercial use.  With an
engine of your own behind `mg_player.h` the program is yours to do anything with.

```
musicgen                      the program
musicgen play                 already playing
musicgen OUT.WAV sec=20       no screen: into a file, and what it cost
  style=0..4 place=N seed=N force=0..100 level=0|1 en|ru
  sounds=0|1 tour=SEC hop=N quit=SEC
  pcm0 | pcmmix | pcmnull     where it sounds (pcmmix, then pcm0)
```

Styles: Wasteland (seven places), Acid, Synthwave, Space, Lo-fi.

| On the screen | With keys |
|---|---|
| the coloured field: gloom - light across, calm - dread upwards | arrows |
| the column beside it: intensity | `+` `-` |
| the strip on top: style and place | `S`, or `1`..`5` for a style |
| play / stop, New piece | space, `N` |
| Parts: touch one to switch it off or hear it alone, drag it sideways for its volume | `P`, arrows, enter, `+` `-` |
| More: smoothness, tempo, treble, volume, sections, loose hits, place sounds, language | `O`, arrows |
| the arrow in the corner: back | esc; from the main page it quits |

A change of mood takes as long as *Smoothness* says, and with it at zero a
change of style goes through silence instead.  Everything one can set is kept in `C:\CFG\MUSICGEN.SET`
(378 bytes: the settings, the number of the piece, and the volumes and mutes of the
parts of every place), written in one go three seconds after the last change, so that
it outlives a pulled plug; the sound does not break.  What the command line asked for
is not kept.  `MUSICGEN.CFG` beside it holds the plain settings as text, written when
the program ends and read when there is no `.SET`.  The page keeps the same bytes.

## In a browser

    node host/web.mjs OUT.html [MUSICGEN.BNK] [clang] [small | MUSICGEN.VOX]

compiles the program for wasm32 (clang and wasm-ld, no library) into one page:
the same screen, mouse for a finger, the same sound - only the presets
also get two sides there (`MG_WIDE`), which the board has no time for.  With `small` it is what the CYD plays.  A page with a bank in it
is for yourself only.

## What it needs

![The screen](screens.png)

About 350 KB, and an FPU; a third of a megabyte more if the kernel cannot map the
bank and it has to be read into memory.  `level=0` is a smaller synthesizer (10 voices,
short echoes) for a slower chip.  When the chip is late the quietest voices are
dropped rather than the sound broken up; the Settings page shows the load.

### A plain ESP32 without external memory

`MUSGEN32.AXE` is the same program built with `MG_SMALL`, for the CYD: put it on
the card as `MUSICGEN.AXE` with the bank beside it.  It lives in about 190 KB of internal
memory: one piece at a time, so a change of place goes through silence instead
of a crossing; 18 voices, 96 tones; a short echo of one side; tables and fonts
read out of flash.  The bank is mapped from flash and the card is let go
while the program runs (44 KB), and mounted again when it ends.

Measured on a CYD (ESP32-D0WD, 240 MHz) at intensity 100 %, through every place and
style, 5 s each: 58-85 % of one core in Wasteland, 20-37 % elsewhere, a single turn
up to 102 % now and then, never behind; 25 KB of internal memory left while it plays.

Measured on an ESP32-S3-CAM (240 MHz, 22 voices, intensity 100 %), going from
place to place every 8 s with the bank: 80-96 % of one core, the worst single
turn 120 %.  Nothing dropped, 12 ms behind at worst against a cushion of 23.
Beginning a crossing takes the composer 155 ms, a bar about 20.
`musicgen pcmnull play force=100 tour=13 quit=90` prints these numbers for any board;
`host/qemushot.py OUT FLASH cost` counts instructions without one.

With the small bank and the instruments (26.12.2026, S3-CAM, intensity 90 %): 19 % in
Chiptune, 57-79 % in Lo-fi, Space and Acid, up to 84 % in Wasteland.
With the 2 MB bank from a card, Wasteland going from place to place every 7 s at
90 %: up to 64 ms behind while two pieces play at once, against 139 ms held by the
mixer (`AHEAD`), and the USB sound card never ran dry; the quietest voices go
meanwhile, down to 9 of 22.  The first start after power-on copies the bank from
the card to flash, about 20 s; the next ones do not.

On a chip with two cores the second one helps (`mg_synth_help`): the renderer
puts the voices of a block into a list, and both take from it until it is empty;
echo and room are one entry of that list, 3 ms late.  Measured sounds share their
tones and stay on the first core.  Nothing waits for the helper to come, so a
busy second core only means less help.  With it Tribe, seed 3, force 70 plays all
its voices (up to 24) where before the limit fell to 6; two pieces at once at
force 95 still lose some.  `log=N` prints every N seconds how it keeps up.  Check
the output of `usb` as well: a sound card that got no memory for its buffers plays
nothing, and to the program that looks like never being late.

## Files

| | |
|---|---|
| `musicgen.c` | two threads, sound output, settings |
| `mg_ui.c` | the screen, painted in 16-line bands |
| `mg_font.c` | generated by `host/mkfont.py` |

`MUSICGEN.BNK` and `MUSICGEN.VOX`, described with the engine, are looked for in
`A:\APPS`, `D:\APPS`, `C:\APPS` and then in the folder `MUSICGEN` beside the
program, which is where the shop puts the files that come with it.

`host/` is for a PC: `mgshot` (pictures of the screen), `fuzz` (random fingers
and keys), `web.*` (the page); `qemushot.py` runs the real thing in QEMU:
pictures, instruction counts, WAVs.

The font is PT Sans, (c) ParaType, SIL Open Font License 1.1
(`apps/browser/font/OFL.txt`).
