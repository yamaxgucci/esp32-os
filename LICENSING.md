# Licensing

ArgonOS uses a split license so the kernel stays free software while
applications and the public SDK stay easy to adopt.

| Tree | License | File |
|---|---|---|
| Kernel (`components/argon_kernel/`, `main/`) and host-tests | **GPL-3.0-or-later** | [LICENSE](LICENSE) |
| Public SDK (`sdk/`), build tools (`tools/`), sample/apps under `apps/` (unless a subdirectory says otherwise) | **Apache-2.0** | [LICENSE.Apache-2.0](LICENSE.Apache-2.0), also [sdk/LICENSE](sdk/LICENSE) |
| The valve amplifier emulator (see the list below) | **PolyForm-Noncommercial-1.0.0** | [LICENSE.PolyForm-Noncommercial-1.0.0](LICENSE.PolyForm-Noncommercial-1.0.0) |
| The music engine, `apps/common/musicgen/` | **PolyForm-Noncommercial-1.0.0** | the same, see [below](#the-music-engine-is-noncommercial-the-program-is-not) |
| QUILT, the song machine: `apps/quilt/`, `apps/common/daw/`, `host-tests/test_daw.c` | **PolyForm-Noncommercial-1.0.0** | the same, see [below](#quilt-is-noncommercial) |
| The synthesizer MORPH: `apps/morph/`, its engine `apps/common/wt/` and their tests | **PolyForm-Noncommercial-1.0.0** | the same, see [below](#the-synthesizer-morph-is-noncommercial) |
| The piano: `apps/piano/`, its engine `apps/common/pno/`, `tools/pno/` and their tests | **PolyForm-Noncommercial-1.0.0** | the same, see [below](#the-piano-is-noncommercial-its-recordings-are-not-ours) |
| The recordings inside it: `apps/piano/*.pno` | **CC-BY-3.0**, Alexander Holm | see [below](#the-piano-is-noncommercial-its-recordings-are-not-ours) |
| Vendored code (`third_party/`, some `apps/*/core`) | Their own licenses | Keep the local `LICENSE` / notices |
| The bitmap fonts (see below) | **Public domain** | no file: nobody owns them |

GitHub’s repository license field should be set to **GPL-3.0** (covers the kernel,
the primary work distributed as the OS image).

## The amplifier emulator is noncommercial

Everything that models the amplifier is under the **PolyForm Noncommercial
License 1.0.0**: use it, modify it, share it, for any purpose that is not
commercial.  Selling it, or selling something built on it, needs a separate
licence from the copyright holder.

    apps/common/tube/         the valve model, the voicing banks, the tone stack
    apps/common/ckt/          the circuit solver: MNA, Newton, the device models
    apps/cktbench/            the bench that measures the solver
    apps/tubebench/           the bench that measures the chain on the chip
    tools/tube_render.c       the tone matching: the walk, the objective, the report
    tools/tube_live.c         the same chain with its knobs, live
    host-tests/test_tube.c    the tests that hold both of those to their numbers
    host-tests/test_ckt.c

Each source file says so in its `SPDX-License-Identifier`, and the two
directories carry a `LICENSE` note beside the code.

### What is deliberately NOT in that list

`tools/nam.c`, `tools/nam.h` and `tools/nam_run.c` stay **Apache-2.0**.  They are
a port of Neural Amp Modeler and of nlpodyssey/waveny, both Apache-2.0, and other
people's work cannot be put under a noncommercial licence by whoever ports it.

`apps/common/ir/` stays Apache-2.0 as well.  It is a partitioned FFT convolution
with no knowledge of amplifiers - `irfx` uses it for reverb - and the fact that
the cabinet happens to be its largest user is not a reason to restrict it.
`apps/common/ckt/ag_mathf.c` is the exception in the other direction: it is a
plain exp/log/pow/sqrt without libm, but it was written for the solver, lives
with it and is only used by it, so it travels with the directory.

`apps/amp/` is a Winamp-style media player and has nothing to do with valves,
whatever its name suggests.

### What this does and does not restrict

A licence grants rights to other people; it does not bind the copyright holder.
The author keeps every right in this code and may sell it, license it
commercially to anyone, or release it under different terms later.  What the
noncommercial licence does is stop **other people** selling it while leaving them
free to use and modify it for themselves.

The emulator is not compiled into the firmware image.  It is app-side code -
nothing under `main/` or `components/` includes it - so the GPL-3.0 image and the
noncommercial emulator are never linked into one distributed binary.  The one
place they do meet is `argon_tests`, which links the kernel and every test
together; that binary is built locally and never shipped, and building it for
yourself is what both licences permit.

## The music engine is noncommercial, the program is not

MUSICGEN is two trees with two licences:

    apps/common/musicgen/     the engine: what composes and what plays, and the
                              tools in its host/ - PolyForm Noncommercial 1.0.0
    apps/musicgen/            the program: screen, settings, sound output, the
                              browser page - Apache-2.0

The program includes the engine's headers and is linked with it, so a built
`MUSICGEN.AXE` or a page made by `host/web.mjs` may be used and passed on for
noncommercial purposes only.  The source of the program alone carries no such
limit.  As with the amplifier, nothing under `main/` or `components/` includes
the engine.

## QUILT is noncommercial

The program and its engine both, unlike MUSICGEN:

    apps/quilt/               the program, its checks and its tools
    apps/common/daw/          the engine
    host-tests/test_daw.c     its tests, a binary of their own

What it is linked with stays as it was: `apps/common/pcm/`, `apps/common/libc/`
are Apache-2.0, the letters of `apps/musicgen/mg_font.c` are PT Sans under the
SIL Open Font License.  A built
`QUILT.AXE` may be used and passed on for noncommercial purposes only; the author
sells it all the same, for the reason given under the amplifier.

## The synthesizer MORPH is noncommercial

All of it, the program as well as the engine:

    apps/morph/                   the program, its page for a browser, its checks
    apps/common/wt/               the engine, the factory tables and sounds
    host-tests/test_wt.c          the tests that hold the engine to its numbers
    host-tests/test_wt_small.c

What it shares with other programs keeps its own licence: the font in
`apps/musicgen/mg_font.c`, the sound output in `apps/common/pcm/`, the SDK.  A
built `MORPH.AXE`, `MORPH32.AXE` or page may be used and passed on for
noncommercial purposes only.  This is about the program: the licence says
nothing of music made with it.  As with the amplifier, nothing under `main/` or
`components/` includes the engine.

## The piano is noncommercial, its recordings are not ours

    apps/piano/                   the program and its checks
    apps/common/pno/              the engine
    tools/pno/                    what makes the instrument from recordings
    host-tests/test_pno.c

`apps/piano/piano.pno` and `piano32.pno` are made from the **Salamander Grand
Piano V3** by **Alexander Holm** (a Yamaha C5), taken from
<https://github.com/sfzinstruments/SalamanderGrandPiano>, licensed under the
[Creative Commons Attribution 3.0 Unported License](http://creativecommons.org/licenses/by/3.0/).
What was changed: four of the sixteen layers; the first tenths of a second of
each note at 22 kHz in 2 or 3 bits a sample, the rest as a table of decaying
tones.  The second piano in them, for the keys up to F#4, is made in the same
way from the **Headroom Piano** by **Bengt Nilsson** (a Yamaha C3, four of its five
layers, the close microphones), taken from
<https://github.com/sfzinstruments/BengtNilsson.HeadroomPiano>, licensed under the
[Creative Commons Attribution 4.0 International License](https://creativecommons.org/licenses/by/4.0/).
Whoever passes the instrument or a built `PIANO.AXE` on has to name both
authors, as this section does; the program names them when
it starts, and so does `docs/user/13-piano.md`.

The program borrows arithmetic from `apps/common/wt/wt_math.*` (the licence of
MORPH, the same) and the font of MUSICGEN.

## Syscall / ABI boundary

The public ABI in `sdk/include/argon/` (headers such as `abi.h`, `argon.h`,
and the thin `libargon` wrappers) is Apache-2.0.

An application or loadable driver that only:

- includes those headers,
- calls the published syscall / API table,
- and does not copy GPL kernel source into itself,

is **not** considered a derivative work of the kernel for licensing purposes.
Such programs may use any license, including proprietary ones.

Linking a program into the same binary as the kernel, or copying GPL kernel
code into an application, does make that combined work subject to the GPL.

## Why GPL-3.0 (not GPL-2.0)

The firmware builds on **ESP-IDF**, which is Apache-2.0. Apache-2.0 is
compatible with GPL-3.0 and not with GPL-2.0 alone.

## Ported code, and where it came from

`tools/nam.c`, `tools/nam.h` and `tools/nam_run.c` play the NAM/TONE3000 amplifier
captures the valve model is measured against. The algorithm, the parameter layout
and the buffering scheme are those of **Neural Amp Modeler** and of
**nlpodyssey/waveny** (with the newer-schema additions from a local fork of the
latter), both **Apache-2.0**; the C here is a port rather than a copy, written
loop-for-loop so that a render can be checked against the original bit for bit.
Kept under `tools/`, so it is Apache-2.0 like the rest of that directory, and the
files say so in their headers.

The capture files themselves (`assets/**/*.nam`) are third-party work by the people
who made them and are **not** in the repository - `.gitignore` excludes them.

GLIDE (`apps/glide`) is Apache-2.0 and its icons are its own; the letters in its
generated `res.c` are PT Sans under the SIL Open Font License, whose text is
`apps/browser/font/OFL.txt`.

## The fonts are public domain, and saying otherwise was a bug

Two files hold nothing but glyph pixels:

    components/argon_kernel/src/dev/font8x16.c   the console and gfx font
    apps/common/font8x8.h                        the same glyphs, half height

and a third copy of the printable rows lives in `apps/marauder/mrd_font.h`,
because an application cannot link kernel code.

They are **font8x8** by Daniel Hepper <daniel@hepper.net>, whose own header
reads, verbatim, `License: Public Domain`, and which is in turn based on
`font8x8.h` by Marcel Sondaas and International Business Machines - the
public-domain VGA fonts. The file as published is vendored at
[`third_party/font8x8/`](third_party/font8x8/), so the evidence for that claim
is in the tree and the build does not reach the network for the pixels it puts
in the firmware. `tools/gen_font8x16.py` doubles every scanline to fill a
sixteen-pixel cell; `tools/gen_font8x8.py` takes every other row back out. Both
operations are mechanical and add no authorship, and the handful of block cells
ArgonOS fills in above code 127 are dedicated to the public domain as well, so
the whole of both tables is unencumbered.

This is written down because the tree said three different things about it. The
8x16 file carried **GPL-3.0-or-later** while its own comment called the glyphs
public domain; the generator that writes that file said **Apache-2.0**; and the
8x8 header said **GPL-3.0-or-later** as well - which mattered, because it is
included by Apache-2.0 applications (`apps/ili9341`, `apps/st7789`,
`apps/desktop`) and would have pulled the GPL over each of them. A licence
cannot be claimed over pixels nobody owns, and it should not be claimed by
accident either.

Both files now carry `SPDX-License-Identifier: LicenseRef-PublicDomain`. That
identifier is not a licence: it records that there is none to give.

## SPDX

Source files carry `SPDX-License-Identifier` headers matching the table above.
