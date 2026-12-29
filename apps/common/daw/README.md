# daw: the song machine of QUILT

No OS under it: C, a struct for everything, no allocation, no files (they come
through `dw_src` and a write function). Runs on a PC in `host-tests/test_daw.c`
and `apps/quilt/host/render.c`.

| file | what |
| --- | --- |
| `dw.h` | every size, type and function; `DW_SMALL` = the sizes for a chip without PSRAM |
| `dw_song.c` | the song: scenes, clips, notes, lanes of knobs, tracks; undo |
| `dw_seq.c` | the clock, who plays when, hands, recording, the queue of MIDI out |
| `dw_voice.c` | the loops that take the time (oscillators, filter, samples) |
| `dw_play.c` | voices, audio pieces, the effect of a track, the sum; two cores |
| `dw_fx.c` | echo, room, limiter, metronome |
| `dw_make.c`, `dw_factory.c`, `dw_demo.c` | recordings calculated in place, sounds, three songs |
| `dw_wav.c`, `dw_sfz.c`, `dw_smf.c`, `dw_file.c` | WAV, .SFZ, .MID, .QLT |

Written from nothing for ArgonOS, PolyForm Noncommercial 1.0.0 (`LICENSE`). Nothing here is taken from
`apps/common/musicgen`, whose synthesizer is another one.
