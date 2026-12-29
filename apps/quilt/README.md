# QUILT.AXE

Songs made of scenes: two synthesizers, audio from the card, MIDI for other
programs and instruments.  For people: `docs/user/11-quilt.md`; why it is made
so: `docs/plans/daw.md`; the engine: `apps/common/daw/README.md`.

| File | What |
|---|---|
| `quilt.c` | threads, card, files, MIDI cords, recording |
| `ql_ui.c` | the screen and the fingers; knows nothing of the system |
| `host/shot.c` | every page as a picture on a PC, words that do not fit, random touches |
| `host/render.c`, `host/look.py` | an example into a WAV on a PC, and what is in it |
| `host/video.c`, `host/video.sh` | the film of QUILT and MORPH, `assets/quilt-morph.mp4` |
| `check.ps1`, `check.py` | `argon quilttest`: the program in QEMU |

Threads: `qltsound` (system core, 5) owns the engine, `qltmate` (application
core, 5) takes tracks off it; when sound is lost they change places; `qltmidi` (5) reads `/dev/midi` and sends each event
of a MIDI track at its time; `qltdisk` (4) reads the card ahead.  The main one
paints and edits the song under a mutex that the engine takes only while it reads
notes for one chunk.

`log=5` prints every five seconds: sound given, gaps, times the card was late,
load, the longest turn and the longest reading of the card; then where a turn
goes, in thousandths.
