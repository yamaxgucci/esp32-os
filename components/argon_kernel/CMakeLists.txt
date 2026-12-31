set(ARGON_KERNEL_SRCS
    "src/boot/kernel.c"
    "src/boot/platform.c"
    "src/boot/board.c"
    "src/boot/recovery.c"
    "src/core/path.c"
    "src/core/cfg.c"
    "src/core/place.c"
    "src/core/place_parse.c"
    "src/core/cmdline.c"
    "src/core/sysconfig.c"
    # api->cfg.app_*: each application's own settings file.
    "src/core/appcfg.c"
    "src/core/appcfg_text.c"
    "src/core/nodename.c"
    "src/dev/battery.c"
    "src/dev/devdefault.c"
    "src/core/journal.c"
    "src/core/log.c"
    "src/core/power.c"
    "src/core/powerctl.c"
    "src/core/reslist.c"
    "src/core/arena.c"
    "src/core/memshape.c"
    "src/console/codepage.c"
    "src/console/screen.c"
    "src/console/vtout.c"
    "src/console/vtin.c"
    "src/console/console.c"
    "src/console/uart_console.c"
    "src/console/telnet_console.c"
    "src/dev/device.c"
    "src/dev/devfs.c"
    "src/dev/devices.c"
    "src/dev/display.c"
    "src/dev/panelrgb.c"
    "src/dev/textpanel.c"
    "src/dev/hidkbd.c"
    "src/dev/hidptr.c"
    "src/dev/hidrep.c"
    "src/dev/btinput.c"
    "src/dev/usbinput.c"
    "src/dev/usbhid.c"
    "src/dev/usbcdc.c"
    "src/dev/audio.c"
    "src/dev/pcmmix.c"
    "src/dev/pcmhw.c"
    "src/dev/pcmusb.c"
    "src/dev/midicore.c"
    "src/dev/midiin.c"
    "src/dev/camera.c"
    "src/dev/draw.c"
    "src/dev/font8x16.c"
    "src/dev/ioclaim.c"
    "src/dev/io.c"
    "src/dev/input.c"
    "src/fs/vfs.c"
    "src/fs/ramfs.c"
    "src/fs/idfvfs.c"
    "src/fs/filemap.c"
    "src/fs/storage.c"
    "src/fs/hostfs.c"
    "src/loader/axeload.c"
    "src/loader/axesig.c"
    "src/loader/licence.c"
    "src/loader/appfs.c"
    "src/loader/loader.c"
    "src/loader/module.c"
    "src/loader/probe.c"
    "src/loader/api.c"
    "src/net/net.c"
    "src/net/netprov.c"
    "src/net/linkprov.c"
    "src/net/nodeproc.c"
    "src/net/nodedev.c"
    "src/net/nodefs.c"
    "src/net/nodedrv.c"
    "src/net/nodehello.c"
    "src/net/noderdev.c"
    "src/net/nodeps.c"
    "src/net/nodeboot.c"
    "src/net/nodeclu.c"
    "src/net/nodestandby.c"
    "src/net/cluframe.c"
    "src/net/espnow.c"
    "src/net/wifimon.c"
    "src/net/sdr.c"
    "src/net/netmsg.c"
    "src/net/netio.c"
    "src/net/spilink.c"
    "src/net/wlink.c"
    "src/net/wtrace.c"
    "src/net/uartlink.c"
    "src/net/rdcodec.c"
    "src/net/rdpaint.c"
    "src/net/httpc.c"
    "src/net/ftpc.c"
    "src/net/ssh.c"
    "src/net/mqtt.c"
    "src/net/modbus.c"
    "src/net/ota.c"
    "src/net/can.c"
    "src/net/onewire.c"
    "src/net/rmt.c"
    "src/net/mcpwm.c"
    "src/proc/proc.c"
    "src/proc/clu.c"
    "src/proc/migrate.c"
    "src/proc/session.c"
    "src/proc/home.c"
    "src/core/edgepull.c"
    "src/proc/threads.c"
    "src/proc/service.c"
    "src/proc/supervisor.c"
    "src/proc/budget.c"
    "src/shell/lineedit.c"
    "src/shell/shell_path.c"
    "src/shell/shell.c"
    "src/shell/cmd_power.c"
    "src/shell/cmd_fs.c"
    "src/shell/cmd_unzip.c"
    "src/shell/cmd_sdr.c"
    "src/shell/cmd_net.c"
    "src/shell/cmd_link.c"
    "src/shell/cmd_midi.c"
    # miniz (reader/inflate only — see third_party/miniz/README.md)
    "../../third_party/miniz/miniz.c"
    "../../third_party/miniz/miniz_tinfl.c"
    "../../third_party/miniz/miniz_zip.c"
    # The file manager is part of the system, not something to be copied onto a
    # board before it is useful.  Same sources as the .AXE in apps/fm, built with
    # AG_BUILTIN: see apps/fm/fm.h.
    "../../apps/fm/fm.c"
    "../../apps/fm/fmops.c"
    "../../apps/fm/fm_ui_text.c"
    # The file operations themselves, shared with the desktop shell: the walk
    # in fsops.c reaches for nothing but the table fsops_argon.c fills in.
    "../../apps/common/fsops/fsops.c"
    "../../apps/common/fsops/fsops_argon.c"
    # Same dual-build idea as fm: shell command `edit`, also buildable as .AXE.
    "../../apps/edit/edit.c")

# See components/argon_port/CMakeLists.txt: `xtensa` is not a component on the
# RISC-V parts, and naming it there fails the configure rather than the link.
if(CONFIG_IDF_TARGET_ARCH_XTENSA)
    set(ARGON_ARCH_REQUIRES xtensa)
else()
    set(ARGON_ARCH_REQUIRES "")
endif()

idf_component_register(
    SRCS ${ARGON_KERNEL_SRCS}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES argon_abi argon_port
    # api->crypto (ABI 0.71): Ed25519, SHA-256 and SHA-512, one copy in flash
    # for every image that checks a signature.  It is a component of its own so
    # a board with no room can leave it out - CONFIG_ARGON_ENABLE_CRYPTO.
    PRIV_REQUIRES argon_crypto
    PRIV_REQUIRES esp_psram esp_timer esp_partition nvs_flash spi_flash
                  esp_system esp_hw_support esp_driver_uart log
                  fatfs wear_levelling vfs sdmmc esp_driver_sdmmc
                  esp_driver_sdspi esp_driver_spi esp_driver_gpio
                  # /sys (C:): littlefs via IDF component manager
                  joltwallet__littlefs
                  # api->io: buses and pins straight through to the chip.
                  # esp_adc is deliberately absent - see ARGON_ENABLE_ADC.
                  esp_driver_i2c esp_driver_ledc
                  ${ARGON_ARCH_REQUIRES})

# Analogue input, off by default: linking esp_adc runs a constructor that stops
# the boot under QEMU, and QEMU is how this system is verified.  See Kconfig.
if(CONFIG_ARGON_ENABLE_ADC)
    idf_component_get_property(adc_lib esp_adc COMPONENT_LIB)
    target_link_libraries(${COMPONENT_LIB} PRIVATE ${adc_lib})
endif()

# Stamp the build with a git description when one is available.
find_package(Git QUIET)
set(ARGON_BUILD_ID "dev")
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --tags
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
        OUTPUT_VARIABLE ARGON_GIT_DESC
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    if(ARGON_GIT_DESC)
        set(ARGON_BUILD_ID "${ARGON_GIT_DESC}")
    endif()
endif()

# Set ARGON_BOOT_TRACE=1 in the environment to bring up a new board: early boot
# messages then go straight to the UART, and ESP-IDF log output stays there too
# instead of being routed through the screen.
if(DEFINED ENV{ARGON_BOOT_TRACE})
    set(ARGON_TRACE_DEF AG_BOOT_TRACE=$ENV{ARGON_BOOT_TRACE})
else()
    set(ARGON_TRACE_DEF AG_BOOT_TRACE=0)
endif()

target_compile_definitions(${COMPONENT_LIB}
    PRIVATE ${ARGON_TRACE_DEF} ARGON_BUILD_ID="${ARGON_BUILD_ID}"
            # For the sources shared with apps/: inside the kernel there is a
            # real C library, and this code is a built-in rather than an image.
            AG_BUILTIN=1 AG_HAVE_LIBC=1)

# Built-in app headers sit next to their sources.
target_include_directories(${COMPONENT_LIB}
    PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../apps/fm"
            "${CMAKE_CURRENT_LIST_DIR}/../../apps/edit"
            "${CMAKE_CURRENT_LIST_DIR}/../../third_party/miniz")

# Kernel unzip: no stdio, no archive writer (compressor stays in ZIP.AXE).
#
# tinfl_decompress under a name of our own: the ROM of the S3, C3, C6 and P4 has
# a function of that name from an older miniz, their .rom.ld assigns the symbol
# outright, and an assignment beats the object file.  The ROM one works on an
# older, larger tinfl_decompressor and writes past the end of ours - the first
# file with Huffman tables of its own stopped the machine (26 Dec 2026, S3 in
# QEMU).  The first ESP32 only PROVIDEs it, so there ours was used all along.
set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/miniz/miniz.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/miniz/miniz_tinfl.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/miniz/miniz_zip.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/shell/cmd_unzip.c"
    PROPERTIES COMPILE_DEFINITIONS
        "MINIZ_NO_STDIO;MINIZ_NO_TIME;MINIZ_NO_DEFLATE_APIS;tinfl_decompress=ag_tinfl_decompress")

target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wall -Wextra -Werror=implicit-function-declaration
    -Wno-unused-parameter)
