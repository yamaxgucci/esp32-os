# wt: a wavetable synthesizer engine

Two table oscillators of up to seven voices each, a sub, noise or a recording,
two filters, three envelopes, four drawn LFOs, four macros, a matrix of sixteen
lines, seven effects.  C, no system calls, no allocation: memory and output
belong to the caller.  `wt.h` is the interface; the program is
[`apps/morph`](../../morph/README.md).

| | |
|---|---|
| `wt.[ch]` | voices, envelopes, LFOs, the matrix, mixing, the limiter |
| `wt_osc.[ch]` | the loops that run for every sample: keep these in fast memory |
| `wt_table.[ch]` | frames, their ten brightnesses, WAV files |
| `wt_expr.[ch]` | formulas |
| `wt_fx.c` | drive, chorus, phaser, EQ, echo, reverb, compressor |
| `wt_preset.c` | a sound as text (`MORPH 1`) |
| `wt_factory.[ch]` | 24 tables, all formulas, and 27 sounds, all made here |

## Why it does not whistle

Each frame is kept with 512, 256 ... 1 harmonics, made through a Fourier
transform, and a note plays the richest one that stays below the limit.
Measured in `host-tests/test_wt.c`, below 16 kHz: a saw on 18 keys, at worst
-76 dB of what is not in it; a sine bent by 40 %, keys 36 to 84, from -47 dB
(mirror) to -92 dB (FM).  The worst that can be asked of it is 512 harmonics of
one height on a low key: -24 dB.

## Rules for changing it

* No `/` on floats and no `sqrtf`: use `wt_rcp`, `wt_sqrt`.  The emulator does
  not know the instructions the compiler makes of them.
* Whatever moves is worked out once in 64 frames and led there in a line.  The
  tests look for steps when a key goes down or up and when any knob is turned.
* No arrays on the stack in what a sound thread calls: `wt_lane.w` is for them.
  4 KB of them there overran a 6 KB stack, and only when a key was down.
* Nothing may be read past a line of the matrix or of a file: both come from
  outside.

`WT_SMALL` builds all of it for a chip without external memory: 70 KB instead of
1.2 MB.  Same patches, other sizes: see `wt.h`, `wt_table.h` and the end of the
room in `wt_fx.c`.

## License

PolyForm Noncommercial 1.0.0, see [LICENSE](LICENSE).
