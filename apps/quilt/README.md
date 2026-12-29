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

Threads: `qltsound` (applications' core, 5) owns the engine, `qltmate` (system
core, 5) takes tracks off it; when sound is lost they change places; `qltdisk`
(system core, 3) reads the card ahead; `qltmain` (applications' core, 4) paints
and edits the song under a mutex that the engine takes only while it reads notes
for one chunk.  A program may have no more than these four, so the first thread
reads `/dev/midi` and sends each event of a MIDI track at its time.  Beside another
program the system may take the sound from 5 to 4.

`log=5` prints every five seconds: sound given, gaps, times the card was late,
load, the longest turn and the longest reading of the card; then where a turn
goes, in thousandths.  With `tour` a finger is put to page after page, and how
long each took from the touch to the picture is printed too.
