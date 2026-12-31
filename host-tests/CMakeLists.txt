# Host-side build of the parts of the kernel that are pure logic: the unit
# tests, and the vtdump tool.
#
#   cmake -S host-tests -B build-host -G Ninja
#   cmake --build build-host
#   ctest --test-dir build-host --output-on-failure
#
# No ESP-IDF and no hardware required.  Use `argon tests` to do all of that.
cmake_minimum_required(VERSION 3.16)
project(argon_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

enable_testing()

set(ARGON_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

# The kernel's crypto library (ABI 0.71): Ed25519 as RFC 8032, SHA-256 and
# SHA-512 as FIPS 180-4.  It lives in the kernel so that an image does not have
# to, and it builds for the host from the same sources, so the tests below sign
# the standard's vectors with the maths that ships.
set(ARGON_CRYPTO_SRCS
    "${ARGON_ROOT}/components/argon_crypto/src/crypto.c"
    "${ARGON_ROOT}/components/argon_crypto/src/sha256.c"
    "${ARGON_ROOT}/components/argon_crypto/vendor/monocypher.c"
    "${ARGON_ROOT}/components/argon_crypto/vendor/monocypher-ed25519.c")

# Everything in the kernel that has no dependency on the chip.  These build for
# the host and the target from the same sources.
set(ARGON_PORTABLE_SRCS
    "${ARGON_ROOT}/components/argon_kernel/src/core/path.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/cfg.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/edgepull.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/place_parse.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/cmdline.c"
    "${ARGON_ROOT}/components/argon_kernel/src/console/codepage.c"
    "${ARGON_ROOT}/components/argon_kernel/src/dev/hidrep.c"
    "${ARGON_ROOT}/components/argon_port/idf/src/uac.c"
    "${ARGON_ROOT}/components/argon_port/idf/src/usbmidi_desc.c"
    "${ARGON_ROOT}/components/argon_kernel/src/dev/midicore.c"
    "${ARGON_ROOT}/components/argon_kernel/src/console/screen.c"
    "${ARGON_ROOT}/components/argon_kernel/src/console/vtout.c"
    "${ARGON_ROOT}/components/argon_kernel/src/console/vtin.c"
    "${ARGON_ROOT}/components/argon_kernel/src/shell/lineedit.c"
    "${ARGON_ROOT}/components/argon_kernel/src/shell/shell_path.c"
    "${ARGON_ROOT}/components/argon_kernel/src/fs/vfs.c"
    "${ARGON_ROOT}/components/argon_kernel/src/fs/ramfs.c"
    "${ARGON_ROOT}/components/argon_kernel/src/dev/device.c"
    "${ARGON_ROOT}/components/argon_kernel/src/dev/devfs.c"
    "${ARGON_ROOT}/components/argon_kernel/src/dev/ioclaim.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/power.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/journal.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/reslist.c"
    "${ARGON_ROOT}/components/argon_kernel/src/core/arena.c"
    "${ARGON_ROOT}/components/argon_kernel/src/loader/axeload.c"
    "${ARGON_ROOT}/components/argon_kernel/src/loader/axesig.c"
    "${ARGON_ROOT}/components/argon_kernel/src/loader/licence.c"
    "${ARGON_ROOT}/components/argon_kernel/src/loader/probe.c"
    "${ARGON_ROOT}/components/argon_kernel/src/net/netmsg.c")

# The shared audio DSP layer is userspace, not kernel, but it is plain
# fixed-point C with no device I/O - so it runs on the host, and it is the
# part of the tree where a wrong constant is silent until somebody listens.
set(ARGON_DSP_SRCS
    "${ARGON_ROOT}/apps/common/dsp/ag_dsp.c"
    "${ARGON_ROOT}/apps/common/synth/ag_osc.c"
    "${ARGON_ROOT}/apps/common/synth/ag_filt.c"
    "${ARGON_ROOT}/apps/common/synth/ag_dist.c"
    "${ARGON_ROOT}/apps/common/synth/ag_fmx.c"
    "${ARGON_ROOT}/apps/common/synth/ag_synth.c"
    "${ARGON_ROOT}/apps/common/smp/ag_smp.c"
    "${ARGON_ROOT}/apps/common/grain/ag_grain.c"
    "${ARGON_ROOT}/apps/common/ir/ag_ir.c"
    "${ARGON_ROOT}/apps/common/ir/ag_fft.c"
    "${ARGON_ROOT}/apps/common/ckt/ag_mathf.c"
    "${ARGON_ROOT}/apps/common/ckt/ag_ckt.c"
    "${ARGON_ROOT}/apps/common/ckt/ag_stage.c"
    # The benchmark's netlists: the host tests check that they are circuits
    # before the guest bench reports what they cost.
    "${ARGON_ROOT}/apps/cktbench/ckt_circuits.c"
    # The one-dimensional valve model: static curves baked from the same solver,
    # with the linear network moved out into sections around them.
    "${ARGON_ROOT}/apps/common/tube/ag_tube.c"
    "${ARGON_ROOT}/apps/common/tube/ag_biq.c"
    "${ARGON_ROOT}/apps/common/tube/ag_os.c"
    "${ARGON_ROOT}/apps/common/tube/ag_tone.c"
    "${ARGON_ROOT}/apps/common/tube/ag_amp.c")

# The remote keyboard's report builder.  Userspace and pure logic, like the DSP
# above, and here for the same reason: what it gets wrong is invisible on the
# far machine - see the header of host-tests/test_kvm.c.
set(ARGON_KVM_SRCS
    "${ARGON_ROOT}/apps/common/kvm/ag_kvm.c"
    "${ARGON_ROOT}/apps/common/kvm/ag_kvmws.c"
    "${ARGON_ROOT}/apps/common/kvm/ag_vid.c")

# The test eUICC (apps/esim) and the P-256 arithmetic under it.
set(ARGON_EUICC_SRCS
    "${ARGON_ROOT}/apps/common/euicc/eu_tlv.c"
    "${ARGON_ROOT}/apps/common/euicc/eu_crypto.c"
    "${ARGON_ROOT}/apps/common/euicc/eu_x509.c"
    "${ARGON_ROOT}/apps/common/euicc/eu_card.c"
    "${ARGON_ROOT}/apps/common/euicc/eu_wire.c"
    "${ARGON_ROOT}/third_party/p256-m/p256-m.c")
# A thousand signatures at -O0 are a minute and a half on the test PC.
set_property(SOURCE "${ARGON_ROOT}/third_party/p256-m/p256-m.c"
             "${ARGON_ROOT}/apps/common/euicc/eu_crypto.c"
             APPEND PROPERTY COMPILE_OPTIONS -O2)
set_source_files_properties("${ARGON_ROOT}/third_party/p256-m/p256-m.c"
    PROPERTIES COMPILE_DEFINITIONS MUL64_IS_CONSTANT_TIME)

set(ARGON_INCLUDES
    "${CMAKE_CURRENT_LIST_DIR}"
    "${ARGON_ROOT}/sdk/include"
    "${ARGON_ROOT}/components/argon_kernel/include"
    # The port contract, answered by the `bare` port.  These sources are the
    # ones that need nothing from the machine, so the only headers they reach
    # for are the ones `bare` already implements in full; anything that needed
    # a scheduler or an allocator would stop here with a readable #error rather
    # than by failing to link.
    "${ARGON_ROOT}/components/argon_port/include"
    "${ARGON_ROOT}/components/argon_port/bare"
    "${ARGON_ROOT}/apps/cc"
    "${ARGON_ROOT}/apps/common/dsp"
    "${ARGON_ROOT}/apps/common/synth"
    "${ARGON_ROOT}/apps/common/smp"
    "${ARGON_ROOT}/apps/common/grain"
    "${ARGON_ROOT}/apps/common/ckt"
    "${ARGON_ROOT}/apps/common/tube"
    "${ARGON_ROOT}/apps/common/kvm"
    "${ARGON_ROOT}/apps/common/pixband"
    "${ARGON_ROOT}/apps/common/ws"
    "${ARGON_ROOT}/third_party/p256-m"
    "${ARGON_ROOT}/apps/cktbench")

# The NAM player has to agree with the reference implementation to the last bit -
# host tests check exactly that - so wherever it is compiled in, the compiler is
# told not to contract a multiply and an add into one rounding step.  On x86-64
# without FMA there is nothing to contract and this changes nothing; on a machine
# where there is, it is the difference between a passing test and a mystery.
if(NOT MSVC)
    set_source_files_properties("${ARGON_ROOT}/tools/nam.c" PROPERTIES
        COMPILE_OPTIONS "-ffp-contract=off")
endif()

# Predictable paths for the scripts that invoke these.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

add_executable(argon_tests
    main.c
    test_path.c
    test_cfg.c
    test_appcfg.c
    test_edgepull.c
    "${ARGON_ROOT}/components/argon_kernel/src/core/appcfg_text.c"
    test_place.c
    test_screen.c
    test_vtout.c
    test_vtin.c
    test_cmdline.c
    test_lineedit.c
    test_shell_path.c
    test_vfs.c
    test_device.c
    test_ioclaim.c
    test_power.c
    test_journal.c
    test_reslist.c
    test_arena.c
    test_twoend.c
    test_axeload.c
    test_axesig.c
    test_licence.c
    test_codepage.c
    test_hidrep.c
    test_uac.c
    test_midi.c
    test_probe.c
    test_cc.c
    test_draw.c
    test_dsp.c
    test_wt.c
    "${ARGON_ROOT}/apps/common/wt/wt.c"
    "${ARGON_ROOT}/apps/common/wt/wt_osc.c"
    "${ARGON_ROOT}/apps/common/wt/wt_fx.c"
    "${ARGON_ROOT}/apps/common/wt/wt_table.c"
    "${ARGON_ROOT}/apps/common/wt/wt_expr.c"
    "${ARGON_ROOT}/apps/common/wt/wt_math.c"
    "${ARGON_ROOT}/apps/common/wt/wt_preset.c"
    "${ARGON_ROOT}/apps/common/wt/wt_factory.c"
    test_ckt.c
    test_tube.c
    test_nam.c
    test_netmsg.c
    test_cluframe.c
    "${ARGON_ROOT}/components/argon_kernel/src/net/cluframe.c"
    test_rempix.c
    test_kvm.c
    test_ws.c
    test_vid.c
    test_desktop.c
    test_fsops.c
    "${ARGON_ROOT}/apps/desktop/dsk_rect.c"
    "${ARGON_ROOT}/apps/desktop/dsk_layout.c"
    "${ARGON_ROOT}/apps/desktop/dsk_paint.c"
    "${ARGON_ROOT}/apps/desktop/dsk_wm.c"
    "${ARGON_ROOT}/apps/desktop/dsk_kbd.c"
    "${ARGON_ROOT}/apps/desktop/dsk_menu.c"
    "${ARGON_ROOT}/apps/desktop/dsk_dlg.c"
    "${ARGON_ROOT}/apps/common/fsops/fsops.c"
    test_rlink.c
    "${ARGON_ROOT}/apps/common/rlink/ag_rlink.c"
    test_atproto.c
    "${ARGON_ROOT}/apps/common/atproto/ag_atproto.c"
    test_rdcodec.c
    "${ARGON_ROOT}/components/argon_kernel/src/net/rdcodec.c"
    # The link to a phone.  Unlike test_rempix.c, which mirrors REMDISP's codec
    # in a copy because a .SYS for Xtensa will not link here, these two are the
    # shipped files: what the test exercises is what PHONE.SYS runs.
    test_phonelink.c
    "${ARGON_ROOT}/apps/common/pixband/ag_pixband.c"
    "${ARGON_ROOT}/apps/common/ws/ag_ws.c"
    test_espldr.c
    "${ARGON_ROOT}/apps/common/esp8266/ag_espldr.c"
    test_stm32ldr.c
    "${ARGON_ROOT}/apps/common/stm32/ag_stm32ldr.c"
    test_segapad.c
    "${ARGON_ROOT}/apps/common/segapad/ag_segapad.c"
    test_cardkb.c
    "${ARGON_ROOT}/apps/common/cardkb/ag_cardkb.c"
    # The test eUICC, against published vectors and a little SM-DP+ of its own.
    test_euicc.c
    ${ARGON_EUICC_SRCS}
    # MD's pad port: the file itself, #included (its save state is stubbed)
    test_mdpad.c
    ${ARGON_CRYPTO_SRCS}
    "${ARGON_ROOT}/tools/nam.c"
    "${ARGON_ROOT}/apps/cc/cc_compile.c"
    test_rv32.c
    "${ARGON_ROOT}/components/argon_kernel/src/dev/draw.c"
    ${ARGON_DSP_SRCS}
    ${ARGON_KVM_SRCS}
    ${ARGON_PORTABLE_SRCS})

# test_mdpad.c #includes MD's pad port, which finds its save state by name.
set_source_files_properties(test_mdpad.c PROPERTIES INCLUDE_DIRECTORIES
    "${ARGON_ROOT}/apps/md/core/savestate")

# host_stub first, for the same reason as the smoke tools below: ag_ir asks
# the kernel for memory, and there is no kernel here.
target_include_directories(argon_tests BEFORE PRIVATE
    "${ARGON_ROOT}/tools/host_stub")
target_include_directories(argon_tests PRIVATE
    "${ARGON_ROOT}/components/argon_kernel/src"
    "${ARGON_ROOT}/components/argon_crypto/include"
    "${ARGON_ROOT}/components/argon_crypto/vendor"
    "${ARGON_ROOT}/tools"
    "${ARGON_ROOT}/apps/common/agvm"
    ${ARGON_INCLUDES}
    "${ARGON_ROOT}/apps/common/ir"
    "${ARGON_ROOT}/apps/common"
    "${ARGON_ROOT}/apps/common/wt")
if(NOT MSVC)
    target_link_libraries(argon_tests PRIVATE m)
endif()

# Compiled in rather than guessed: the working directory differs between running
# the executable directly and running it through ctest.
target_compile_definitions(argon_tests PRIVATE
    AG_FIXTURE_DIR="${CMAKE_CURRENT_LIST_DIR}/fixtures"
    AG_TREE_ROOT="${ARGON_ROOT}"
    AG_HOST=1)

# The vendored crypto is not ours to fix, and its warnings are not ours to
# silence one by one.  It is also the one place in this tree where a compiler
# warning could be about the thing being done rather than about style, so it
# keeps its own file list and its own flag rather than a blanket -w.
if(NOT MSVC)
    set_source_files_properties(
        "${ARGON_ROOT}/components/argon_crypto/vendor/monocypher.c"
        "${ARGON_ROOT}/components/argon_crypto/vendor/monocypher-ed25519.c"
        PROPERTIES COMPILE_OPTIONS "-w")
endif()

# Renders a raw serial transcript into the screen it produces, using the
# kernel's own screen module.
add_executable(vtdump
    "${ARGON_ROOT}/tools/vtdump/vtdump.c"
    "${ARGON_ROOT}/components/argon_kernel/src/console/codepage.c"
    "${ARGON_ROOT}/components/argon_kernel/src/console/screen.c")

target_include_directories(vtdump PRIVATE ${ARGON_INCLUDES})

# The board's own compiler, run here.  Not a test by itself: it is what makes a
# change to the code generator answerable - compile every example before and
# after and compare the hashes.
add_executable(cchost
    "${ARGON_ROOT}/tools/cchost/cchost.c"
    "${ARGON_ROOT}/apps/cc/cc_compile.c")

target_include_directories(cchost PRIVATE
    "${ARGON_ROOT}/apps/cc"
    "${ARGON_ROOT}/apps/common/agvm"
    ${ARGON_INCLUDES})

target_compile_definitions(cchost PRIVATE AG_HOST=1)

# A picture encoded by the real encoder, for tools/phonepage.py to replay at a
# browser.  The page's three decoders are the half of the phone link that the
# two-board rig cannot judge, and writing the encoder a second time in Python
# to test them would be a second thing to be wrong - see ag_pixband.h.
add_executable(pixband_sample
    "${ARGON_ROOT}/tools/pixband_sample.c"
    "${ARGON_ROOT}/apps/common/pixband/ag_pixband.c")

target_include_directories(pixband_sample PRIVATE
    "${ARGON_ROOT}/apps/common/pixband")

# Listening files.  Not tests - ears catch things numbers do not - but they
# are built here so the engines they render cannot quietly stop compiling.
# Run build-host/engine_smoke to write build/listen/*.wav.
add_executable(engine_smoke
    "${ARGON_ROOT}/tools/engine_smoke.c"
    "${ARGON_ROOT}/apps/common/dx7/ag_dx7.c"
    "${ARGON_ROOT}/apps/common/fm/ag_fm.c"
    ${ARGON_DSP_SRCS})

add_executable(synth_smoke
    "${ARGON_ROOT}/tools/synth_smoke.c"
    ${ARGON_DSP_SRCS})

# The circuit solver, rendered so it can be heard - including the same preamp
# with and without oversampling, which is the one difference no peak or RMS
# measurement in test_ckt.c can show.
add_executable(ckt_smoke
    "${ARGON_ROOT}/tools/ckt_smoke.c"
    ${ARGON_DSP_SRCS})

# Runs a real recording through the amplifier model and the reverb.  Takes a
# wav on the command line, so it is a tool rather than a fixed render.
add_executable(ckt_play
    "${ARGON_ROOT}/tools/ckt_play.c"
    ${ARGON_DSP_SRCS})

# Measures the convolution engine against the same convolution in double
# precision.  A tool rather than a test because it needs a recording, but the
# number it prints is the one that says whether the IR is clean.
add_executable(ir_check
    "${ARGON_ROOT}/tools/ir_check.c"
    ${ARGON_DSP_SRCS})
# Add AG_IR_TRACE=1 here to make ag_ir print each block's working scales.  Off
# by default because it is pages of output; on when a number in ir_check moves
# and the question is which shift moved it.

# The same amplifier with every compromise removed: double precision, no
# tables, no antialiasing trick, Newton to 1e-12, long filters.  Slow on
# purpose - it exists to say whether an artefact belongs to the circuit or to
# the arithmetic that runs it cheaply.
add_executable(ckt_exact "${ARGON_ROOT}/tools/ckt_exact.c")
if(NOT MSVC)
    target_link_libraries(ckt_exact PRIVATE m)
endif()

# The NAM captures are 48 kHz and everything else here is 44.1.  A resampler
# that coloured the top octave would ruin a test about a high-frequency buzz,
# so this one is a ten-thousand-tap polyphase sinc.
add_executable(wavrate
    "${ARGON_ROOT}/tools/wavrate.c"
    "${ARGON_ROOT}/tools/wavrate_core.c")
target_include_directories(wavrate PRIVATE "${ARGON_ROOT}/tools")
if(NOT MSVC)
    target_link_libraries(wavrate PRIVATE m)
endif()

# The one-dimensional valve model: prints the baked curves, the three filter
# responses and what oversampling is worth, and renders a take through it.
# It also plays the NAM captures itself now - the reference a fit is measured
# against is made in memory rather than by three passes through files.
add_executable(tube_render
    "${ARGON_ROOT}/tools/tube_render.c"
    "${ARGON_ROOT}/tools/nam.c"
    "${ARGON_ROOT}/tools/wavrate_core.c"
    "${ARGON_ROOT}/apps/common/tube/ag_tube.c"
    "${ARGON_ROOT}/apps/common/tube/ag_biq.c"
    "${ARGON_ROOT}/apps/common/tube/ag_os.c"
    "${ARGON_ROOT}/apps/common/tube/ag_tone.c"
    "${ARGON_ROOT}/apps/common/tube/ag_amp.c"
    "${ARGON_ROOT}/apps/common/ckt/ag_ckt.c"
    "${ARGON_ROOT}/apps/common/ckt/ag_mathf.c"
    # The cabinet, because the chain ends there and the int16 boundary in front
    # of it is a real place for a level to go wrong.
    "${ARGON_ROOT}/apps/common/ir/ag_ir.c"
    "${ARGON_ROOT}/apps/common/ir/ag_fft.c")
# host_stub first: ag_ir asks the kernel for memory and there is no kernel here.
target_include_directories(tube_render BEFORE PRIVATE
    "${ARGON_ROOT}/tools/host_stub")
target_include_directories(tube_render PRIVATE ${ARGON_INCLUDES}
    "${ARGON_ROOT}/tools"
    "${ARGON_ROOT}/apps/common/ir")
if(NOT MSVC)
    target_link_libraries(tube_render PRIVATE m)
endif()

# The same chain, but played at the sound card in a loop with the knobs live.
# Windows only, because it talks to winmm; everything it drives is portable.
if(WIN32)
    add_executable(tube_live
        "${ARGON_ROOT}/tools/tube_live.c"
        # The capture, for the live reference: see g_ref_src in tube_live.c.
        "${ARGON_ROOT}/tools/nam.c"
        "${ARGON_ROOT}/apps/common/tube/ag_tube.c"
        "${ARGON_ROOT}/apps/common/tube/ag_biq.c"
        "${ARGON_ROOT}/apps/common/tube/ag_os.c"
        "${ARGON_ROOT}/apps/common/tube/ag_tone.c"
        "${ARGON_ROOT}/apps/common/tube/ag_amp.c"
        "${ARGON_ROOT}/apps/common/ckt/ag_ckt.c"
        "${ARGON_ROOT}/apps/common/ckt/ag_mathf.c"
        "${ARGON_ROOT}/apps/common/ir/ag_ir.c"
        "${ARGON_ROOT}/apps/common/ir/ag_fft.c")
    target_include_directories(tube_live BEFORE PRIVATE
        "${ARGON_ROOT}/tools/host_stub")
    target_include_directories(tube_live PRIVATE ${ARGON_INCLUDES}
        "${ARGON_ROOT}/apps/common/ir"
        "${ARGON_ROOT}/tools")
    # winmm for the old path, ole32/uuid for WASAPI - see the note above wa_open.
    target_link_libraries(tube_live PRIVATE winmm ole32 uuid avrt)
    # Optimised even though nothing else here is: the float cabinet is a direct
    # 4410-tap convolution, about 100 M multiplies a second, and it has to keep
    # up with the sound card rather than with a progress bar.  The tool prints
    # its measured cost at startup, so this is checked rather than hoped.
    if(MSVC)
        target_compile_definitions(tube_live PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(tube_live PRIVATE /W4 /O2)
    else()
        target_link_libraries(tube_live PRIVATE m)
        target_compile_options(tube_live PRIVATE
            -O2 -Wall -Wextra -Wno-unused-parameter)
    endif()
endif()

# The NAM/TONE3000 captures every fitted voicing is measured against, played in
# this tree rather than by a Go binary in a temporary directory.  Optimised for
# the same reason tube_live is: it is 10 000 multiplies a sample and a take is
# eight seconds long.
add_executable(nam_run
    "${ARGON_ROOT}/tools/nam_run.c"
    "${ARGON_ROOT}/tools/nam.c")
target_include_directories(nam_run PRIVATE "${ARGON_ROOT}/tools")
if(MSVC)
    target_compile_definitions(nam_run PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(nam_run PRIVATE /W4 /O2)
else()
    target_link_libraries(nam_run PRIVATE m)
    # No fast math and no FMA contraction, on purpose: this has to agree with a
    # reference implementation to the last bit, and both of those change the
    # order and the width of the arithmetic.  See the note in tools/nam.h.
    target_compile_options(nam_run PRIVATE
        -O2 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter)
endif()

# Two renders, one knob apart: says whether a change is audible before anyone
# has to listen to it.
add_executable(wavdiff "${ARGON_ROOT}/tools/wavdiff.c")
target_include_directories(wavdiff PRIVATE ${ARGON_INCLUDES})
if(NOT MSVC)
    target_link_libraries(wavdiff PRIVATE m)
endif()

foreach(smoke engine_smoke synth_smoke ckt_smoke ckt_play ir_check)
    # host_stub first: it supplies the ag_malloc/ag_free that ag_ir and ag_fx
    # would otherwise take from the real syscall table, which has no kernel
    # behind it here.
    target_include_directories(${smoke} BEFORE PRIVATE
        "${ARGON_ROOT}/tools/host_stub")
    target_include_directories(${smoke} PRIVATE
        ${ARGON_INCLUDES}
        "${ARGON_ROOT}/apps/common/dx7"
        "${ARGON_ROOT}/apps/common/fm"
        "${ARGON_ROOT}/apps/common/fx"
        "${ARGON_ROOT}/apps/common/ir")
endforeach()

# The valve stages keep their counts for the tools that read them: a fitting
# pass asks whether a stage's axis covered the signal.  The firmware does not
# define this, because on the board they are five read-modify-writes inside
# the loop that has to finish within the block and nothing there reads them.
foreach(target argon_tests ckt_smoke ckt_play ir_check ckt_exact tube_render
        engine_smoke synth_smoke)
    target_compile_definitions(${target} PRIVATE AG_TUBE_STATS=1)
endforeach()

# And what each stage handed on, for the tool that draws it.  Same reasoning
# as the counters above: a store per stage per oversampled sample, and on a
# board nothing reads them - sixteen stores a sample at four stages and four
# times oversampling, for a number that never leaves the chip.
foreach(target argon_tests tube_render ckt_play ckt_exact)
    target_compile_definitions(${target} PRIVATE AG_AMP_TAPS=1)
endforeach()

foreach(target argon_tests vtdump cchost pixband_sample engine_smoke
        synth_smoke ckt_smoke ckt_play ir_check wavdiff wavrate ckt_exact
        tube_render)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wno-unused-parameter)
    endif()
endforeach()

add_test(NAME argon_tests COMMAND argon_tests)

# The same eUICC as a program, for an LPA on this machine to talk to: see
# tools/esim/bridge.py.
add_executable(eucard
    "${ARGON_ROOT}/tools/esim/eucard.c"
    ${ARGON_EUICC_SRCS}
    "${ARGON_ROOT}/components/argon_crypto/src/sha256.c")
target_include_directories(eucard PRIVATE
    "${ARGON_ROOT}/apps/common/euicc"
    "${ARGON_ROOT}/components/argon_crypto/include"
    ${ARGON_INCLUDES})
target_compile_definitions(eucard PRIVATE AG_HOST=1 _CRT_RAND_S)

# The framed link's protocol, both ends and a lossy wire in one process.  Its
# own executable because it stands the port's locks, clock and randomness in
# with stubs (wlink_stub/, first on the path), and every other test reaches
# those headers through the `bare` port.
add_executable(wlink_tests
    test_wlink.c
    "${ARGON_ROOT}/components/argon_kernel/src/net/wlink.c")
target_include_directories(wlink_tests BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/wlink_stub")
target_include_directories(wlink_tests PRIVATE
    "${ARGON_ROOT}/components/argon_kernel/src"
    ${ARGON_INCLUDES})
if(MSVC)
    target_compile_definitions(wlink_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(wlink_tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
target_compile_definitions(wlink_tests PRIVATE ARGON_NO_WTRACE)
add_test(NAME wlink_tests COMMAND wlink_tests)

# A neighbour's screen end to end: the painter's passes drawn into a
# framebuffer that must equal the frame after each (test_rdpaint.c).  Its
# own executable for the same reason as the one above: the painter's port
# is stubbed (rdpaint_stub/).
add_executable(rdpaint_tests
    test_rdpaint.c
    "${ARGON_ROOT}/components/argon_kernel/src/net/rdcodec.c")
target_include_directories(rdpaint_tests BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/rdpaint_stub")
target_include_directories(rdpaint_tests PRIVATE
    "${ARGON_ROOT}/components/argon_kernel/src"
    ${ARGON_INCLUDES})
if(MSVC)
    target_compile_definitions(rdpaint_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(rdpaint_tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
target_compile_definitions(rdpaint_tests PRIVATE ARGON_NO_WTRACE)
add_test(NAME rdpaint_tests COMMAND rdpaint_tests)

# The wavetable synthesizer in the sizes of a chip without external memory: the
# same files with another #define, so they cannot share a program with test_wt.
file(GLOB ARGON_WT "${ARGON_ROOT}/apps/common/wt/*.c")
add_executable(wt_small_tests test_wt_small.c ${ARGON_WT})
target_compile_definitions(wt_small_tests PRIVATE WT_SMALL)
target_include_directories(wt_small_tests PRIVATE "${ARGON_ROOT}/apps/common/wt")
target_compile_options(wt_small_tests PRIVATE ${ARGON_WARNINGS})
if(NOT MSVC)
    target_link_libraries(wt_small_tests PRIVATE m)
endif()
add_test(NAME wt_small_tests COMMAND wt_small_tests)

# The piano, and the piano of a chip without external memory: one test, built
# twice, each with its own instrument.
file(GLOB ARGON_PNO "${ARGON_ROOT}/apps/common/pno/*.c")
foreach(pno_which "pno_tests;piano.pno" "pno_small_tests;piano32.pno")
    list(GET pno_which 0 pno_name)
    list(GET pno_which 1 pno_file)
    add_executable(${pno_name} test_pno.c ${ARGON_PNO} "${ARGON_ROOT}/apps/common/wt/wt_math.c")
    target_compile_definitions(${pno_name} PRIVATE "PNO_FILE=\"${ARGON_ROOT}/apps/piano/${pno_file}\"")
    target_include_directories(${pno_name} PRIVATE "${ARGON_ROOT}/apps/common/pno" "${ARGON_ROOT}/apps/common/wt")
    target_compile_options(${pno_name} PRIVATE ${ARGON_WARNINGS} -O2)
    if(NOT WIN32)
        target_link_libraries(${pno_name} PRIVATE m)
    endif()
    add_test(NAME ${pno_name} COMMAND ${pno_name})
endforeach()
target_compile_definitions(pno_small_tests PRIVATE PNO_SMALL)

# What a program keeps ready in the mixer: spent it is made anew, too much runs out.
add_executable(pcm_stock_tests test_pcm_stock.c)
target_compile_options(pcm_stock_tests PRIVATE ${ARGON_WARNINGS} -O2)
add_test(NAME pcm_stock COMMAND pcm_stock_tests)

# A USB MIDI keyboard's life in the port, on a scripted host library
# (usb_stub/): the file that ships, #included.
add_executable(usbmidi_tests
    test_usbmidi.c
    "${ARGON_ROOT}/components/argon_port/idf/src/usbmidi_desc.c")
target_include_directories(usbmidi_tests BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/usb_stub")
target_include_directories(usbmidi_tests PRIVATE ${ARGON_INCLUDES})
if(MSVC)
    target_compile_definitions(usbmidi_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(usbmidi_tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
add_test(NAME usbmidi_tests COMMAND usbmidi_tests)

# /dev/midi and /dev/midiout between programs, on a stand-in kernel (midi_stub/),
# and the mixer's gate: the files that ship, #included.
add_executable(midiout_tests
    test_midiout.c
    "${ARGON_ROOT}/components/argon_kernel/src/dev/midicore.c")
target_include_directories(midiout_tests BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/midi_stub")
target_include_directories(midiout_tests PRIVATE
    "${ARGON_ROOT}/components/argon_kernel/src"
    ${ARGON_INCLUDES})
if(MSVC)
    target_compile_definitions(midiout_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(midiout_tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
add_test(NAME midiout_tests COMMAND midiout_tests)

# /dev/pcmmix as it ships, under programs that write each in its own way, in a
# time that is only a number (pcm_stub/).
find_package(Threads REQUIRED)
add_executable(pcmmix_tests test_pcmmix.c)
target_include_directories(pcmmix_tests BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/pcm_stub")
target_include_directories(pcmmix_tests PRIVATE
    "${ARGON_ROOT}/components/argon_kernel/src"
    ${ARGON_INCLUDES})
target_link_libraries(pcmmix_tests PRIVATE Threads::Threads)
if(NOT MSVC)
    target_compile_options(pcmmix_tests PRIVATE -std=gnu11 -Wall -Wextra -Wno-unused-parameter)
endif()
add_test(NAME pcmmix_tests COMMAND pcmmix_tests)

# The console's text panel: which lock is held while a driver draws.
add_executable(textpanel_tests test_textpanel.c
    "${ARGON_ROOT}/components/argon_kernel/src/console/screen.c")
target_include_directories(textpanel_tests BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/pcm_stub")
target_include_directories(textpanel_tests PRIVATE
    "${ARGON_ROOT}/components/argon_kernel/src"
    ${ARGON_INCLUDES})
if(NOT MSVC)
    target_compile_options(textpanel_tests PRIVATE -std=gnu11 -Wall -Wextra -Wno-unused-parameter)
endif()
add_test(NAME textpanel_tests COMMAND textpanel_tests)

# QUILT's engine, twice: as it is, and in the sizes of a chip without external
# memory (the same files with another #define).
file(GLOB ARGON_DAW "${ARGON_ROOT}/apps/common/daw/*.c")
foreach(kind daw_tests daw_small_tests)
    add_executable(${kind} test_daw.c ${ARGON_DAW})
    target_include_directories(${kind} PRIVATE "${ARGON_ROOT}/apps/common/daw")
    if(MSVC)
        target_compile_definitions(${kind} PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
    else()
        target_compile_options(${kind} PRIVATE -std=gnu11 -O1 -Wall -Wextra)
        target_link_libraries(${kind} PRIVATE m)
    endif()
    add_test(NAME ${kind} COMMAND ${kind})
endforeach()
target_compile_definitions(daw_small_tests PRIVATE DW_SMALL)
