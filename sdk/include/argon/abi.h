/*
 * ArgonOS - public application binary interface.
 *
 * This header is the single source of truth for the contract between the
 * kernel and third-party applications (.AXE) and drivers (.SYS).  It is
 * compiled into both sides, so it must stay free of any kernel-private or
 * ESP-IDF-private type.
 *
 * Compatibility rules (see docs/00-architecture.md, section 4):
 *   - every sub-table starts with `size`, so callers can feature-probe;
 *   - new functions are appended to the END of a sub-table  -> minor + 1;
 *   - new sub-tables are appended to the END of ag_api_t     -> minor + 1;
 *   - anything else (signature change, removal, reorder)     -> major + 1;
 *   - an appended member is marked AG_SINCE_<minor> (see AG_ABI_BASELINE):
 *     applications are stamped with the baseline, not the newest minor.
 *
 * This header is Apache-2.0 (see LICENSING.md).  Using only this ABI does not
 * make an application a derivative of the GPL kernel.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef ARGON_ABI_H
#define ARGON_ABI_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Minor goes up when the table grows: a new call at the end of a subtable, or a
 * subtable that stops being NULL.  An image built against an older minor keeps
 * running, which is why the loader compares them rather than demanding a match.
 *
 * 0.2 added the proc and task subtables, and proc->interrupted with them.
 * 0.3 added con->codepage and con->set_codepage at the end of the con subtable.
 * 0.4 made dev stop being NULL: the device registry, /dev, and the ioctl
 *     numbering with it.
 * 0.5 made io stop being NULL: pins, interrupts and the buses.  io->adc_read is
 *     NULL unless the build asked for the ADC - see AG_HAS.
 * 0.6 appended add / remove / get_priv on dev: a .SYS module can publish a
 *     device from ag_driver_init and take it back on unload.
 * 0.7 appended probe_hint on dev: during a probe-driven load, ag_driver_init
 *     can ask which bus and address matched.
 * 0.8 made gfx stop being NULL: soft RGB565 framebuffer, acquire/release,
 *     primitives, and built-in 8x16 text.
 * 0.9 added soft-draw: pixel/line/circle/fill_circle/poly_* / fill_convex.
 * 0.10 appended inp->btn / inp->pad: HostFS PADPUSH live buttons (SMS/Asteroids).
 * 0.11 appended inp->btnp and extended ag_btn (C/START/X/Y/Z/MODE); pad()
 *      also returns high bytes (which 3/4).  Input layer + /dev/joy0.
 * 0.12 made net stop being NULL (when the build enables networking): TCP
 *      listen/accept/connect/send/recv plus ready/wait_ready/ifaddr.
 * 0.13 appended net->set_nonblock.
 * 0.14 added api->audio (I2S or discard stub) and AG_AXE_NEEDS_AUDIO.
 * 0.15 pcmnull built-in; AG_IOC_AUDIO_GETFMT/SETFMT; I2S/virt via .SYS drivers.
 * 0.16 appended gfx clip / clip_reset / stroke_rect / fill_round_rect.
 * 0.17 appended gfx blit_key + stateful blit_bind / blit_copy / blit_keyed
 *      (RGB565 chroma blit; CC-friendly ≤6-arg path).
 * 0.18 appended inp->inject: push ag_event_t into the console/input queue
 *      (MOUSEVIRT /dev/mouse0 → POINTER_* for gfx apps).
 * 0.19 appended sys->module_on_unload so .SYS can close TCP listens on reload.
 * 0.22 appended optional per-open session ops on ag_dev_ops (multi-open devices
 *      such as /dev/pcmmix); built-in software PCM mixer.
 * 0.23 defined ag_display_ops_t; soft fb0 publishes it via dev->ops(h).
 * 0.24 soft gfx: ag_gfx_text(bg=AG_GFX_TRANS) skips off-bits; blit() blends
 *      AG_PIX_ARGB8888 (LE bytes B,G,R,A) onto the RGB565 surface.  No new
 *      vtable slots.
 * 0.25 appended gfx->text_fit: 8×16 text clipped to a pixel width, with
 *      "..." when the string does not fit.
 * 0.26 appended blit_src_rect / blit_scaled / blit_tiled (nearest RGB565 on
 *      the bound source) and poly_uv / poly_fill_tex (bilinear UV on quads,
 *      affine triangles otherwise).
 * 0.27 appended text_info / text_row / text_cursor to ag_display_ops_t: the
 *      console as characters, for a panel a framebuffer will not fit on.
 * 0.28 defined ag_input_ops_t: an AG_DEV_INPUT driver the kernel polls for
 *      events, for hardware that has to be asked rather than interrupting.
 * 0.29 appended io->spi_config: the clock for one chip on a shared bus.
 * 0.44 appended units / span_w / span_h to ag_input_ops_t: an input driver
 *      that measures in pixels rather than console cells says so, and the
 *      kernel scales its span to the surface instead of multiplying a cell.
 *      A touchscreen under a graphical shell loses eight pixels in nine
 *      otherwise, and has to agree with the kernel about whose grid it is.
 * 0.30 appended blit_rect to ag_display_ops_t: a rectangle of pixels the
 *      kernel owns, for a panel whose glass is larger than any framebuffer
 *      the machine driving it can afford.
 * 0.31 appended gfx->present: an application's own pixels on the panel, for a
 *      machine where the system framebuffer is absent or the wrong shape.
 * 0.32 appended fs->map / fs->unmap: a file's bytes at an address, read only,
 *      staged into flash - for data too big to hold and too fixed to need to.
 * 0.33 appended net->resolve: a name into an address.  Without it every
 *      connect() in an application needs a dotted quad, which is not how
 *      anything on a network is written down.
 * 0.34 added api->ble (NULL unless the build has the BLE peripheral): a small
 *      BLE-MIDI surface - advertise as a MIDI device and send notes - so a
 *      graphical app can be a MIDI controller a phone plays.
 * 0.35 made api->power stop being NULL: what the machine is set to, and a
 *      transition an application is told about before it happens.  With
 *      AG_IOC_DISPLAY_BACKLIGHT beside it, for the panel driver that owns the
 *      pin the light is on.
 * 0.36 power: a transition now says who asked for it.  An automatic one is
 *      advisory and harmless; one a person typed is an order, and a process
 *      that does not answer that it is fit for the new mode is ended.
 *      power->declare replaces power->hold, and the answer that used to veto
 *      (HOLD) is now the admission that gets a process killed (UNFIT).
 * 0.37 power: AG_POWER_CRUISE, a step down that costs a third of the speed and
 *      nothing else, taken by the system whenever no process has said it needs
 *      the full clock.  It renumbers ag_power_mode_t, which is why it is worth
 *      a line of its own: ECO and DOZE moved up by one.
 * 0.38 radio, given to applications past the one thing BLE-MIDI already gave:
 *      api->ble grows the general central and peripheral it always wrapped in
 *      the shell - observe the air, connect to a device and read/write any
 *      characteristic, or be a device a phone reads and writes (NULL entries
 *      unless the build has CONFIG_ARGON_BLE_CENTRAL / _PERIPHERAL).  And a new
 *      api->wifimon appears - promiscuous capture, channel, filter, and raw
 *      802.11 injection - NULL unless CONFIG_ARGON_NET_WIFI_MON, which is off by
 *      default: the frame-forging radio is a build-time choice, and the ABI slot
 *      follows it.  Wi-Fi station/AP control and ESP-NOW stay shell-only on
 *      purpose (see docs/04-roadmap.md): the link is the system's to raise, and
 *      an application already has TCP, DNS and its own address over it.
 * 0.39 api->wifi: the rest of the radio, past capture and injection - the same
 *      station, access point and ESP-NOW the shell drives, now an application's
 *      to drive too.  0.38 held these back "on purpose"; a graphical Wi-Fi tool
 *      is the application that changes the calculus, because it is the thing a
 *      person points at the air with, and it cannot be one if raising the link
 *      is somebody else's job.  Station (scan/connect/disconnect/status) is
 *      present whenever the build has the radio (CONFIG_ARGON_NET_WIFI); the
 *      access-point entries are NULL without CONFIG_ARGON_NET_WIFI_AP and the
 *      ESP-NOW entries NULL without CONFIG_ARGON_NET_ESPNOW - probe with AG_HAS.
 *      api->wifi itself is NULL on a board with no radio at all (QEMU).
 * 0.40 ble->adv_raw: raw, non-connectable BLE advertising - a caller-built
 *      payload under a spoofed random address, rebroadcast on every call.  It is
 *      to BLE advertising what wifimon->tx_raw is to 802.11: the injection half
 *      of the radio, for a tool that forges the advertisements a phone shows as
 *      pairing pop-ups.  NULL without CONFIG_ARGON_BLE_PERIPHERAL.
 * 0.41 api->cam: the DVP capture engine (LCD_CAM + DMA) as a primitive a
 *      loadable sensor driver drives, so the sensor's register tables live in a
 *      .SYS rather than in the image.  The firmware carries only the thin
 *      transport; the driver configures it with the sensor's pins/format and
 *      pulls frames.  NULL without CONFIG_ARGON_ENABLE_CAMERA (off by default -
 *      no camera in QEMU, and it is a board's peripheral, not the chip's).
 * 0.42 pointer events carry pixels, always, and ag_coninfo_t gained cell_w /
 *      cell_h so a text application can get back to a column and a row.
 *      Before this the same field meant cells from a terminal or a touchscreen
 *      and pixels from a virtual mouse, and an application could not tell -
 *      so graphical ones (grain, amp, doom) mishandled every tap.  The console
 *      is still a grid of cells, because that is what a text console is; what
 *      changed is that a pointer is a position on a surface and is now reported
 *      as one.  A terminal has no pixels of its own, so the kernel scales its
 *      column and row by the cell size on the way in.
 * 0.43 ag_net_ops_t: the class vtable for an AG_DEV_NET device, and the first
 *      time dev->ops() means anything for a class other than a display.  A .SYS
 *      that speaks to an external radio coprocessor (Wi-Fi, GSM/LTE...) over a
 *      wire publishes it, and the kernel routes its whole socket path through
 *      it when the operator says `net use <dev>` - so a board can carry no
 *      built-in radio at all and still reach the network, the radio being a
 *      chip on a bus like any other .SYS.  One provider is active at a time; the
 *      built-in stack is the default.  Append-only: nothing an existing image
 *      calls has moved.
 * 0.47 the two lines above, merged.  0.43's ag_net_ops_t came off the radio
 *      line and 0.44-0.46 - input units, another slot's screen and its
 *      cursor, a prompt in a slot of its own - off the desktop line, and
 *      each line had bumped this number for itself while the other was
 *      being written.  An image built from this carries all of them, so it
 *      needs a number larger than either, and that is all 0.47 means.
 *
 *      The numbers were handed out in parallel and some are spoken for
 *      twice: worktree-cluster calls its own additions 0.47 and
 *      worktree-usb-kvm calls its 0.45.  Whichever of those lands next has
 *      to RENUMBER rather than assume its number is free - and the check is
 *      one line: `git show <branch>:sdk/include/argon/abi.h | grep MINOR`.
 *
 *      ---- worktree-cluster's line, 0.48-0.62 (the numbers it used) ----
 * 0.48 ag_net_ops_t grew a station half - wifi_start/stop/scan/connect/
 *      disconnect/status - so that a radio at the far end of a wire answers
 *      `wifi scan` and `wifi connect` too, not only sockets.  Without it the
 *      operator has to know which board holds the radio, which is exactly what
 *      an external radio exists to avoid.  The six are NULL on a provider that
 *      is not a Wi-Fi radio - a GSM modem has sockets and no networks to list -
 *      so probe with AG_HAS.
 *
 *      It is 0.48 and not 0.47 because the line above says to check, and the
 *      check said no: this branch had called its own additions 0.47 while 0.47
 *      was being spent on merging the radio and desktop lines.  Renumbered
 *      rather than assumed, which is the whole point of that note.
 *
 *      api->wifi changed meaning with it.  It is no longer NULL merely because
 *      the image has no built-in radio, because a build that can BIND one could
 *      grow a radio at any moment and k_api is const, in flash, shared
 *      read-only with every application - it cannot follow.  It now means "this
 *      system could reach a radio", and station calls answer -AG_ENODEV while
 *      none is there.  An application that wants the old answer calls
 *      wifi->status() and reads that code, which it needed to do anyway: a
 *      radio switched off looked identical from a table of pointers.  The
 *      access-point and ESP-NOW halves are unchanged and still need this chip's
 *      own radio; RLINK carries the station half and no more.
 *      AG_WIFI_SSID_MAX and the ap/status structs moved up the header to sit
 *      above both users; nothing about them changed.

 * 0.49 AG_DEV_LINK and ag_link_ops_t: the wire to another node of the same
 *      system, as a device class of its own.  Not AG_DEV_NET and not
 *      AG_DEV_CHAR, and the difference is the reason it exists - a net device
 *      reaches somebody else's machine over somebody else's protocol, a char
 *      device is a stream with no idea what is in it, and this carries
 *      MESSAGES between two halves of one system, each with a channel and a
 *      deadline.  A byte stream cannot express that: by the time the bytes are
 *      on the wire, whatever knew which of them were urgent is gone.  The
 *      class is appended, so no existing one moves - a class is a number
 *      inside a .SYS built months ago.

 * 0.50 task->svc_start / svc_stopping: a task a loadable driver may own.
 *      create() refuses a caller with no process, so until now a .SYS could
 *      only poll from callbacks the kernel happened to make - which cannot
 *      watch a wire.  A service task belongs to the MODULE, the kernel stops
 *      it when the module is unloaded, and it runs BELOW every application
 *      because a driver task above them has already cost this project a game.
 *
 * 0.51 ag_link_stats_t gained rto_ms and srtt_ms: the retransmission timeout
 *      the link measured, and the round trip behind it.  Without them a
 *      retransmit count cannot be read - frames going out twice with nothing
 *      lost, corrupt or duplicated means the acknowledgement was late, not
 *      that the wire dropped anything, and the two have opposite cures.
 *      Appended, so a .SYS built before this reads exactly what it did.
 *
 * 0.52 api->clu, and ag_link_ops_t gained info().
 *
 *      api->clu is one program running on every core of every node - threads
 *      of one job, spread over the boards, passing data to each other by
 *      message because there is no memory they share.  Everything before it
 *      moved whole PROGRAMS between nodes; this is the first thing that lets
 *      ONE program have the second board's cores.  See ag_clu_api_t.
 *
 *      info() is what makes that portable across wires.  Everything above the
 *      link had the UART's numbers built in - 232-byte payloads and timeouts
 *      sized for 400 KB/s - and a quad SPI or a parallel bus would have had to
 *      pretend to be a UART to fit.  A driver now states its largest message
 *      and its nominal rate, and the layers above ask instead of assuming.
 *      NULL on a driver built before this: probe with AG_HAS and fall back to
 *      the conservative pair, which is exactly what the UART gives.
*
 * 0.53 AG_AXE_CAN_MIGRATE and proc->migrate_wanted/save/restore: moving a
 *      running program to another board, by CONSENT.  A program promises it
 *      can be moved, notices the request where it is safe to, packs what it
 *      needs, and reopens its own files and devices on the other side -
 *      because those are different objects there and nothing else can know
 *      what it was holding.  Only the bytes it hands over travel; the arena,
 *      the handles and the screen do not.  See AG_AXE_CAN_MIGRATE.
 *
 * 0.54 ag_link_ops_t gained send_a() and recv_a(): the same two calls with the
 *      addressing a relay needs.
 *
 *      Until now a frame had a channel and a class and no destination, so a
 *      board could only ever talk to the neighbour on the other end of its
 *      wire - and a leaf of a three-board cluster could not reach the leaf on
 *      the other side of the middle one at all.  The middle board now RELAYS a
 *      message addressed past it, and to do that it must be told the
 *      destination, the source and the class: the destination to decide
 *      whether to relay and out of which wire, the source because that is what
 *      the far end addresses its answer to and a relay that overwrote it would
 *      send every answer to itself, and the class because CONTROL, BULK and
 *      STREAM have independent sequence spaces - a relayed frame promoted or
 *      demoted between them would be acknowledged by one end and invisible to
 *      the other.  See ag_link_addr_t.
 *
 *      APPENDED, not substituted, and that is not tidiness: flashing is per
 *      partition, so there is a window where this kernel is running with the
 *      driver image still on C: from the build before.  A changed signature
 *      would have that kernel call the old function with the new arguments -
 *      no error, wrong arguments, on the wire everything else depends on.  The
 *      pair is therefore new entries past `info`, and a driver that does not
 *      provide them is REFUSED at bind with a line saying so rather than bound
 *      in a degraded mode: a driver that accepts but cannot address is the
 *      worst of the three outcomes, because the cluster looks alive, the
 *      direct-neighbour traffic works, and only the frames addressed past the
 *      middle are delivered locally or addressed wrongly.
 *
 * 0.55 api->usbd: the USB-OTG peripheral as a DEVICE, lent to an application
 *      for a session it owns.  The port installs TinyUSB on demand, cycles the
 *      internal PHY away from the console and back, and forwards the MSC
 *      callbacks to a table the application registers; the application decides
 *      which block device to lend, whether it is writable, when the session
 *      ends, and what to print.  NULL unless CONFIG_ARGON_USB_MSC (off by
 *      default) - probe with AG_HAS.  Stage 1 is read-only: the write hook is
 *      refused and the host mounts the volume read-only.
 *
 * 0.56 api->spi_slave_open and spi_slave_xfer: the same three wires from the
 *      other end of the clock.
 *
 *      Until now every SPI bus in the system was a master's: the clock was
 *      always ours to drive and a chip select always ours to pull.  A cluster
 *      wire between two of these boards is the cheapest link either of them
 *      has, and it needs the other half - a board that the neighbour clocks.
 *      So slave_open takes the select as an INPUT pin the peer drives, and it
 *      takes it there rather than on a transfer, because the driver holds that
 *      pin from the moment it is initialized; slave_xfer then waits for the
 *      peer and reports a timeout as a timeout, since a slave that returned
 *      success for a block nobody clocked would hand its caller a frame
 *      assembled out of nothing.  See ag_port_spi_slave_open.
 *
 *      APPENDED past spi_config, for the reason written out at 0.54: a kernel
 *      can be running against a driver image from the build before, so the two
 *      entries go past the end of the struct and a driver built before them
 *      leaves them NULL.  Probe with AG_HAS - a NULL here says this driver's
 *      SPI cannot be a slave, which is a fact about the driver and not a
 *      failure of the call.
 *
 *      The pad drive strength that makes such a link carry frames at all is
 *      not an ABI entry: it is a property of one board's wiring and is set per
 *      bus from BOARD.CFG - `spi<bus>.drive` in docs/03-board-config.md.
 *
 * 0.57 api->spi_link_open / close / write / read: the slave end of a bus kept
 *      ARMED, which is what turns "a bus that can be a slave" into a link.
 *
 *      0.56 gave a driver the slave's half of the clock and one transaction of
 *      its own to wait on.  That is the whole of what a slave is, and it is not
 *      enough to carry a link: the peer owns the select, so a block that arrives
 *      while the driver is between one transfer and the next is not delayed, it
 *      is LOST.  Measured, on this project's own two boards: the receiving slave
 *      accepted 92 frames while logging 238 gaps and 99 bad, and the master
 *      retransmitted 87% of what it sent.  Nothing was wrong with the wire - the
 *      driver simply could not be back in a transfer before the next select
 *      pulse, and no amount of care in a driver fixes that, because the driver's
 *      loop is application time and the wire's rate is not.
 *
 *      So the queue is kept armed by the kernel, at a PRIORITY THE KERNEL
 *      CHOOSES, and what a driver gets is bytes.  That split is the point of
 *      these four and not a detail of them: the service knows nothing about
 *      frames, channels or classes - a block boundary is not a frame boundary -
 *      and the driver knows nothing about transactions, DMA-capable buffers or
 *      the window.  A .SYS cannot have the priority (0.50 says why, and the
 *      reason stands), so the listening end of a wire belongs to the system.
 *
 *      spi_link_open takes the bus as a slave with the select INPUT its peer
 *      drives, the block every transaction carries in both directions, and the
 *      rate the peer is expected to clock at; the pins and the clock come from
 *      BOARD.CFG's spi<bus> section exactly as the master path gets them, which
 *      is why there is no pin argument here.  write returns the bytes it took,
 *      or -AG_EAGAIN when the transmit ring is full rather than blocking or
 *      dropping; read waits up to its timeout for bytes the peer clocked.
 *      close stops the service task, waits for it and gives the bus back.
 *
 *      APPENDED past spi_slave_xfer, for the reason written out at 0.54 and
 *      0.56: an image from the build before leaves them NULL.  A driver that
 *      finds them NULL has the slave bus of 0.56 and no more - probe with
 *      AG_HAS, and expect the gaps above if it uses it that way.
 *
 *      spi_link_stats and ag_spilink_stats_t came with them, in this same
 *      number, after the first hardware round in which the slave wedged and the
 *      close line - the whole instrument for the gap question - printed
 *      nothing, because the board never got far enough to close the link.  What
 *      the wedge was: with the peer quiet, the armed transactions are never
 *      completed, so they are never reaped, so the pool stays full and there is
 *      nothing for the task to do.  A task that retries in that state without
 *      blocking is a task SPINNING AT A PRIORITY ABOVE EVERY APPLICATION, and
 *      the board it starves looks hung - every command timing out at the
 *      console of a machine that is otherwise fine.  The service now blocks on
 *      every path that has nothing to do, and rebuilds the slave interface when
 *      nothing has been clocked for a whole second, because a slot is freed
 *      only by its owner reaping it and armed-but-never-clockable blocks are
 *      otherwise a pool that stays full until the board is reflashed.  The
 *      counters are readable while it happens because this is the failure that
 *      cannot be caught after the fact.
 *
 *      ag_link_stats_t gained rx_refused and rx_dropped under this same number
 *      rather than one of its own, because they answer the question that entry
 *      is about - was the wire working - for the half of it no counter could
 *      previously see.
 *
 *      What they could not see: a link was acknowledging frames whose message
 *      it then dropped because its own receive queue was full.  That is
 *      permanent loss reported to the layers above as success, and it showed up
 *      as nothing but a file transfer that wrote a short file and said it had
 *      finished.  Every counter on the wire was clean, because the loss was
 *      after the wire.  The pair tells the two kinds apart, and their cures are
 *      opposite: a message REFUSED is the peer's to send again and a message
 *      DROPPED is not.  See the fields themselves.
 *
 *      Neither field is safe to append on its own, and that is worth stating
 *      where the next person will append: ag_link_stats_t carries no size and
 *      no version, so a driver built before this writes only the fields it
 *      knows and leaves these two holding whatever was in the caller's struct.
 *      The caller's struct is the larger one, which is the safe direction - but
 *      only if it is ZEROED first.  The kernel's wrapper
 *      (ag_linkprov_stats, src/net/linkprov.c) now does that before it calls a
 *      driver's stats(), so an older driver leaves zeros here and not stack
 *      garbage.  Any future append needs the same guarantee and has it.
 *
 *      ---- main's line, 0.48-0.52 (fallout-cxx, phone, BLE) ----
 * 0.52 appended ble->adv_notify: the peripheral pushes bytes to the connected
 *      client as a GATT notification (board->phone), the direction the phone
 *      link over BLE needs - a client cannot poll fast enough for a screen.
 * 0.51 appended task->stack_left: how much of the current task's stack has
 *      never been touched, for code that runs on a stack it does not own.  A
 *      driver called from a display callback spends the drawing application's,
 *      and PHONE.SYS on a board with no framebuffer spends a band encoder and
 *      all of lwIP of it - three board resets in seventeen runs, each one a
 *      stack overflow in the application that drew.  A rectangle not sent is a
 *      screen that does not update; a stack overflow is a board that reboots.
 * 0.50 appended net->reset: a connection thrown away rather than closed, for
 *      a peer that has stopped reading.  `close` promises to deliver what is
 *      queued and TCP keeps that promise indefinitely, so a deaf peer holds the
 *      block and every buffer on it - 11520 bytes queued and 32 KB of heap,
 *      measured, returned only by taking the interface down.  Needs
 *      CONFIG_LWIP_SO_LINGER, now on in sdkconfig.defaults.
 * 0.49 appended text_scroll to ag_display_ops_t: the console moved up by so
 *      many rows, for a panel that can move its own picture.  Before it, a
 *      scroll was reported to every renderer as damage to every row - true,
 *      and the most expensive true thing available: on the CYD an application
 *      printing eleven lines a second made the console send each of them 23
 *      times, 9.4 KB/s of an 11.5 KB/s line, with the shell's own echo queued
 *      behind it.  Optional; a driver that leaves it NULL is sent every row as
 *      before.
 * 0.48 sys->module_task: a task that belongs to a loadable driver rather than
 *      to a process, so a driver can do work that takes milliseconds without
 *      charging it to whoever called in.  Until this, every driver was a
 *      collection of callbacks on the caller's thread, and a screen at the end
 *      of a wire made the game that drew a frame wait for the frame to go out.
 *      The module owns the task and unload waits for it.
 *
 *      This is the renumbering the paragraph above asks for: the work is
 *      commit 2ec139a on `worktree-fallout-cxx`, where it was written as 0.43
 *      and board-verified in that shape, and 0.43 was spoken for here by
 *      ag_net_ops_t before it could land.  Nothing about it changed but the
 *      number.
 *
 * 0.63 the two lines above, merged (25 Sep 2026), as 0.47 merged two before
 *      them: each had numbered 0.48 onwards for itself.  main's members
 *      keep their places - Fallout's engine is built outside the tree and
 *      carries main's offsets - and the cluster's come after them in every
 *      struct both lines grew: io (uart_dma_* then spi_slave/spi_link/
 *      uart_link), task (stack_left then svc_start/svc_stopping) and the
 *      api root (store then clu, usbd).  Every in-tree image is rebuilt;
 *      one built on the cluster line before this reads the wrong members.
 *
 * 0.64 appended ble->adv_recv, adv_mtu and radio_on: every write a client made,
 *      in order (adv_last_write keeps one, and a key's down and up arrive
 *      milliseconds apart), how much one notification carries, and whether
 *      the system has the radio up - so PHONE.SYS can serve over BLE without
 *      raising the radio itself.  Numbered past worktree-cluster's 0.63, which
 *      already spent 0.52-0.63 on its own line; 0.53-0.63 are not in main.
 *
 * 0.65 AG_LINK_BACKGROUND, and AG_LINK_CLASSES is 4 (27 Sep 2026): reliable,
 *      and only on what the other classes leave - a file beside a picture and
 *      sound.  Behind every other class on every board it crosses, and
 *      windowed from end to end.  A link driver built before this refuses
 *      class 3 as one it does not know, so NODELINK and LINKSPI are rebuilt
 *      with it.
 *
 * 0.66 AG_SPILINK_IDLE: a block only into a wire with nothing waiting to go.
 * 0.67 ag_link_addr_t.budget_ms and AG_SPILINK_BUDGET: how long a message
 *      may wait to go, said by whoever sends it; the link sends the soonest
 *      due first and knows nothing of what the bytes are.
 *      Background written this way takes the wire's idle time and nothing
 *      else, so a picture behind it waits for one block of it, not a window.
 *      A flag an older driver never sets; nothing moves.
 *
 * 0.68 appended ag_display_ops_t::held: the kernel tells each display driver
 *      when an application takes the screen and when it lets it go, so a
 *      screen at the end of a wire says "picture" or "console" from the board
 *      instead of guessing from traffic.  Optional; NULL is the old behaviour.
 *
 * 0.69 the USB-KVM branch landing on main at last - renumbered from the
 *      0.43-0.45 it used on its own line, which main had long since spent.
 *      The board as a keyboard and absolute pointer for another computer
 *      (/dev/usbhid0, ag_usbhid_frame_t, AG_IOC_USBHID_STATUS); a WinUSB
 *      vendor pipe beside it that carries the far machine's picture back
 *      (/dev/usbcdc0, AG_IOC_USBCDC_STATUS); and an MSC flash drive that
 *      carries the agent onto a machine that has never seen the device.  No
 *      relative mouse - a relative step becomes an absolute one a layer up
 *      (apps/common/kvm).  No new api-table slot: these are character devices
 *      and ioctls, so nothing an existing image calls has moved.
 *
 * 0.70 the amplifier's branch, which had numbered its own additions 0.69
 *      before the USB-KVM branch landed on main with that number first.
 *      Two things: AG_DEV_FX, a device class for anything that processes a
 *      block of sound, so an effect is found, held and revoked the way every
 *      other device already is; and sys->audio_live, which answers whether a
 *      converter is clocking frames right now.  The second exists because
 *      reading the flash switches the cache off for both cores, so anything
 *      about to touch a file can ask first instead of taking a block of
 *      somebody's audio with it.  Both optional: an image that never asks is
 *      unaffected.
 *
 * 0.70 on the shop's line (cyd-sdfix), which numbered its additions on its
 *      own until the two lines met on 1 Nov 2026 - the same number, a
 *      different table, so both stand and an image of either 0.70 loads:
 *      appended net->http_request: one HTTP(S) exchange through the kernel's
 *      own client, as the shop's board half needs it.
 *
 *      `ag_http_fetch` is a kernel function and applications do not have it;
 *      what they have is raw TCP (api->net), and an HTTP client written a
 *      second time inside a .AXE is a second set of timeouts and a second
 *      chance to lose the first kilobyte of a body.  So the client the kernel
 *      already has - redirects, chunked bodies, "open the file only after 2xx",
 *      TLS - is published as one call rather than compiled again.
 *
 *      The response body goes to `dest`, an absolute path; `dest` NULL means
 *      the caller wants the status and not the answer, and the body is counted
 *      and discarded.  `status` gets the last status code seen (0 when the
 *      request never reached a server).  `method` is "GET" or "POST" and
 *      nothing else, because a typo here goes out on the wire; `headers` is a
 *      run of "Name: value\r\n" lines, which is what the Authorization header
 *      the shop needs is spelled as.  A POST that is redirected becomes a GET
 *      unless the server answered 307 or 308, so a form post cannot press its
 *      own button twice.
 *
 *      Silent on the console: this is the path an application polls with, and
 *      a poll that prints is a program typing over somebody else's screen.  An
 *      application that wants to say something says it itself.
 *
 *      APPENDED past resolve for the reason written out at 0.54: an image from
 *      the build before leaves it NULL, and AG_HAS answers "no".  Unlike the
 *      optional members elsewhere, the slot is never NULL in a build that has
 *      the network at all: without CONFIG_ARGON_ENABLE_NET the whole table is
 *      absent, and api->net being NULL is how a caller learns that.
 *
 * 0.72 AG_AXE_LICENSED (27 Oct 2026): a program bought in the shop, its parts
 *      XORed for one account's key (argon/licence.h), undone by the loader
 *      with C:\STORE\OWNER.KEY.  The shop stamps such a copy 0.72, so a kernel
 *      that does not know the flag refuses it by version instead of running
 *      the keystream as code.  Nothing in the api table moves.
 *
 * 0.73 io->spi_write_start / spi_write_wait (30 Oct 2026): a write out of the
 *      caller's buffer that is on the wire while the caller carries on.  The
 *      CYD's panel driver sends from one half of its row buffer while the
 *      next rows are copied into the other; synchronous, the core that draws
 *      MD's picture sat out every bit of it.  APPENDED past uart_link_recv2.
 *
 *      Merged 1 Nov 2026 at 0.73: every addition above is in its own table or
 *      a flag of its own, so nothing moved for either line's images.
 *
 * 0.77 fs->media (3 Nov 2026): an application lets the card go and mounts it
 *      again - the Mega Drive picks a game from the card and then needs the
 *      card's memory for the machine.  APPENDED past unmap.
 *
 * 0.78 io->i2c_steps (9 Nov 2026): writes and reads to one chip back to back
 *      under repeated STARTs, as many in one transaction as the controller
 *      holds - a 6-button pad behind a PCF8574 forgets its count in ~400 us
 *      and eight transfers had a program's gap between each.  APPENDED past
 *      spi_write_wait.
 *
 * 0.79 proc->then (10 Nov 2026): a command line the caller's slot runs after
 *      the caller has ended - so a launcher need not stay in memory under
 *      what it launched.  APPENDED past migrate_restore.
 *
 * 0.80 api->usbnet (21 Nov 2026): the board as a USB network card for a PC,
 *      its cable the board's Wi-Fi station (NETUSB.AXE).  APPENDED past crypto;
 *      NULL in every build without CONFIG_ARGON_USB_NET.
 *
 * 0.81 appended ag_gfx_api_t::glass, glass_back, glass_show (the lcd28b line,
 *      which numbered them 0.69 on its own until it took main in on
 *      24 Nov 2026): the two buffers of a panel the chip scans out itself
 *      (the 640x480 RGB glass of the Touch-LCD-2.8B), for an application
 *      that draws its frame straight into the one not on show - no system
 *      picture, one pass over PSRAM.  APPENDED past present, so an image
 *      built on that line at 0.69 finds them where it left them.  Optional;
 *      an older application never asks.
 *
 * 0.82 con->wire_open, wire_read, wire_write, wire_close (22 Dec 2026): the
 *      port the console is on, lent to one application as plain bytes.  A
 *      file through the console is text - each byte escaped into two and a
 *      half, decoded a key at a time, the line stopped by XOFF - and that was
 *      1.8 KB/s of an 11.5 KB/s line.  APPENDED past cursor_of_slot.
 *
 * 0.83 api->sdr (27 Dec 2026): snapshots of what the 2.4 GHz receiver's
 *      converter saw, before any modem.  APPENDED past usbnet; NULL in every
 *      build without CONFIG_ARGON_SDR.
 *
 * 0.84 crypto->random (27 Dec 2026): the chip's random generator.  An image
 *      had the clock and nothing better, and a key made from the clock is
 *      not a key (apps/esim).  APPENDED past ed25519_verify.
 *
 * 0.85 proc->keep_edges (31 Dec 2026): a program that uses the bottom edge of
 *      the glass itself says so.  A pull up from there leaves any program for
 *      the home program, when one is installed.  APPENDED past then.
 */
#define AG_ABI_MAJOR 0u
#define AG_ABI_MINOR 85u

/* ------------------------------------------------------------------------ */
/* Basic types                                                              */
/* ------------------------------------------------------------------------ */

/* Negative on failure (-AG_Exxx), >= 0 on success. */
typedef int32_t ag_err_t;

typedef int32_t ag_handle_t; /* file / device / socket handle, < 0 is invalid */
typedef int32_t ag_pid_t;
typedef uint64_t ag_time_t; /* microseconds since boot */

#define AG_INVALID_HANDLE ((ag_handle_t)-1)

enum ag_errno {
    AG_OK = 0,
    AG_EPERM = 1,     /* operation not permitted                */
    AG_ENOENT = 2,    /* no such file, device or symbol         */
    AG_EINTR = 4,     /* interrupted by signal / stop request   */
    AG_EIO = 5,       /* hardware or media I/O error            */
    AG_EBADF = 9,     /* invalid handle                         */
    AG_EAGAIN = 11,   /* would block / try again                */
    AG_ENOMEM = 12,   /* out of memory                          */
    AG_EACCES = 13,   /* access denied                          */
    AG_EBUSY = 16,    /* resource is exclusively held           */
    AG_EEXIST = 17,   /* already exists                         */
    AG_ENODEV = 19,   /* no such device                         */
    AG_ENOTDIR = 20,  /* not a directory                        */
    AG_EISDIR = 21,   /* is a directory                         */
    AG_EINVAL = 22,   /* invalid argument                       */
    AG_ENFILE = 23,   /* handle table full                      */
    AG_ENOSPC = 28,   /* no space left on device                */
    AG_EROFS = 30,    /* read-only filesystem                   */
    AG_ERANGE = 34,   /* value out of range                     */
    AG_ENOSYS = 38,   /* not implemented in this build/profile  */
    AG_ENOTSUP = 45,  /* not supported by this device           */
    AG_ETIMEDOUT = 60,/* operation timed out                    */
    AG_EABI = 90,     /* ABI mismatch                           */
    AG_EFORMAT = 91,  /* malformed executable / file format     */
    AG_EKILLED = 92,  /* process was terminated by supervisor   */
};

/* ------------------------------------------------------------------------ */
/* Feature probing                                                          */
/* ------------------------------------------------------------------------ */

/*
 * Which firmware an application runs on, and what it may call without asking.
 *
 * An image's header carries the OLDEST minor it runs on (AG_APP_ABI_MINOR, see
 * argon.h), and a kernel loads any image whose minor is not newer than its own.
 * Until 18 Nov 2026 that stamp defaulted to the SDK's current minor, so every
 * rebuild claimed the newest firmware there was: a program that called nothing
 * past 0.9 was refused by a board one minor behind, and from the board's side
 * that looked like "old programs stop running on new firmware" - the program
 * was old, its stamp was not.
 *
 * Now the stamp defaults to AG_ABI_BASELINE, and every table member appended
 * after the baseline carries the minor that brought it (AG_SINCE_nn).  Naming
 * such a member directly from an image stamped older is a compile ERROR,
 * because on firmware that predates it the read goes past the end of the table
 * and calls whatever is there.  Two ways out, both deliberate:
 *   - ask first: AG_HAS(tbl, fn), or AG_GET(tbl, fn) for the pointer itself
 *     (NULL when absent).  Both read the table's own size and are safe on
 *     every firmware;
 *   - or say the program needs it: `#define AG_APP_ABI_MINOR 77u` before
 *     argon.h, and firmware older than that refuses it by version.
 *
 * The baseline is 0.63 because that is the first number with one meaning:
 * below it main and the cluster line numbered on their own, and 0.53-0.62
 * are refused outright (ag_axe_validate).  0.70 was spent twice with different
 * members, so what came in either 0.70 is marked 0.71, the first number that
 * has both.
 *
 * Appending a member: mark it AG_SINCE_<new minor>, adding that minor's line
 * below if it has none.  Only api tables an application CALLS are marked; ops
 * tables a driver fills in (ag_display_ops_t and the rest) are not, because
 * filling in a slot an older kernel never reads is harmless.  The kernel does
 * not define AG_APP_ABI_MINOR and sees no marks at all.
 */
#define AG_ABI_BASELINE 63u

#if defined(AG_APP_ABI_MINOR) && defined(__GNUC__)
#define AG__LATE(n)                                                         \
    __attribute__((deprecated("appended in ABI 0." #n                       \
                              ": ask with AG_HAS/AG_GET, or #define "       \
                              "AG_APP_ABI_MINOR " #n "u before argon.h")))
/* An error and not a warning: the warning is what a build log hides. */
#pragma GCC diagnostic error "-Wdeprecated-declarations"
#define AG__QUIET(expr)                                                     \
    (__extension__({                                                        \
        _Pragma("GCC diagnostic push")                                      \
        _Pragma("GCC diagnostic ignored \"-Wdeprecated-declarations\"")     \
        __typeof__(expr) ag__quiet_v = (expr);                              \
        _Pragma("GCC diagnostic pop")                                       \
        ag__quiet_v;                                                        \
    }))
#else
#define AG__LATE(n)
#define AG__QUIET(expr) (expr)
#endif

#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 64
#define AG_SINCE_64 AG__LATE(64)
#else
#define AG_SINCE_64
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 71
#define AG_SINCE_71 AG__LATE(71)
#else
#define AG_SINCE_71
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 73
#define AG_SINCE_73 AG__LATE(73)
#else
#define AG_SINCE_73
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 76
#define AG_SINCE_76 AG__LATE(76)
#else
#define AG_SINCE_76
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 77
#define AG_SINCE_77 AG__LATE(77)
#else
#define AG_SINCE_77
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 78
#define AG_SINCE_78 AG__LATE(78)
#else
#define AG_SINCE_78
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 79
#define AG_SINCE_79 AG__LATE(79)
#else
#define AG_SINCE_79
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 80
#define AG_SINCE_80 AG__LATE(80)
#else
#define AG_SINCE_80
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 82
#define AG_SINCE_82 AG__LATE(82)
#else
#define AG_SINCE_82
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 83
#define AG_SINCE_83 AG__LATE(83)
#else
#define AG_SINCE_83
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 84
#define AG_SINCE_84 AG__LATE(84)
#else
#define AG_SINCE_84
#endif
#if defined(AG_APP_ABI_MINOR) && AG_APP_ABI_MINOR < 85
#define AG_SINCE_85 AG__LATE(85)
#else
#define AG_SINCE_85
#endif

/*
 * True when `tbl` exists, is new enough to contain `fn`, and `fn` is non-NULL.
 * Usage:  if (AG_HAS(ag_api()->fs, rename)) { ... }
 *
 * AG_GET is the same question answered with the pointer: the member, or NULL
 * when this firmware does not have it.  For a member past the image's own
 * minor it is the way to call it:
 *     ag_err_t (*media)(bool) = AG_GET(g_ag_api->fs, media);
 *     if (media != NULL) media(false);
 */
#define AG__HAS(tbl, fn)                                                    \
    ((tbl) != NULL &&                                                       \
     (tbl)->size >= (uint32_t)(__builtin_offsetof(__typeof__(*(tbl)), fn) + \
                               sizeof((tbl)->fn)) &&                        \
     (tbl)->fn != NULL)
#define AG_HAS(tbl, fn) AG__QUIET(AG__HAS(tbl, fn))
#define AG_GET(tbl, fn) AG__QUIET(AG__HAS(tbl, fn) ? (tbl)->fn : NULL)

/* ------------------------------------------------------------------------ */
/* sys - identity, logging, lifetime                                        */
/* ------------------------------------------------------------------------ */

typedef enum {
    AG_LOG_ERROR = 0,
    AG_LOG_WARN = 1,
    AG_LOG_INFO = 2,
    AG_LOG_DEBUG = 3,
    AG_LOG_TRACE = 4,
} ag_log_level_t;

typedef struct {
    char     os_name[16];    /* "ArgonOS"                                   */
    char     os_version[16]; /* "0.1.0"                                     */
    char     build[24];      /* git describe                                */
    char     chip[16];       /* "esp32s3"                                   */
    char     board[24];      /* board pack id                               */
    char     profile[8];     /* "full" | "lite" | "nano"                    */
    uint32_t cpu_hz;
    uint8_t  cpu_cores;
    uint8_t  app_core; /* core index dedicated to the foreground app        */
    uint16_t abi_major;
    uint16_t abi_minor;
} ag_sysinfo_t;

typedef struct ag_sys_api {
    uint32_t size;

    void (*info)(ag_sysinfo_t *out);
    void (*log)(ag_log_level_t lvl, const char *tag, const char *fmt, ...);
    void (*vlog)(ag_log_level_t lvl, const char *tag, const char *fmt,
                 va_list ap);

    /* Terminate the calling process.  Does not return. */
    void (*exit)(int code);
    /* Abort with a message; produces a crash record.  Does not return. */
    void (*panic)(const char *msg);

    /* Optional / experimental entry points, looked up by name. */
    void *(*sym)(const char *name);

    /* Human readable text for an ag_errno value. */
    const char *(*strerror)(ag_err_t err);

    /* Tell the supervisor the process is alive (per-process watchdog). */
    void (*heartbeat)(void);

    /*
     * ABI 0.19: during ag_driver_init only — register teardown (close listen
     * sockets, etc.) before the image is unmapped on drv unload/replace.
     */
    void (*module_on_unload)(void (*fn)(void));

    /*
     * ABI 0.45: give a session slot a shell of its own, and say which slot
     * got it.
     *
     * For a desktop that wants a prompt in a window.  `slot` below zero
     * means any free one, which is what a window asking for a prompt
     * actually wants - it has no business choosing a slot number, and
     * nothing else in the ABI lets it enumerate them.  `cwd` may be NULL
     * for the root.
     *
     * Returns the slot, or a negative error: -AG_ENOSPC when every slot
     * already has something in it.
     */
    int32_t (*prompt_in_slot)(int slot, const char *cwd);

    /*
     * ABI 0.48: during ag_driver_init only — a task of the module's own.
     *
     * task->create is the application's, and it refuses a caller with no
     * process: a thread belongs to a process and dies with it, and a driver has
     * no process to belong to.  So every driver in this system has been a
     * collection of callbacks running on whoever called in - which is right for
     * a register write and wrong for anything that takes milliseconds.  A
     * screen at the end of a serial wire is the case that forced this: three
     * hundred milliseconds of a frame going out, charged to the game that drew
     * it, when the wire could just as well be fed from a task of its own.  A
     * screen at the end of a network is the same case again, with an accept()
     * and an HTTP request in it.
     *
     * The module owns it.  Unload calls the module_on_unload hook first - which
     * is where the driver tells its task to stop - and then waits for the task
     * to return before the image is unmapped, because unmapping code a task is
     * still inside is a fault that names the wrong culprit.  A task that will
     * not return refuses the unload rather than taking the machine down.
     *
     * The task must therefore watch a flag and return.  Do not call exit.
     *
     * `flags` is ag_thread_flags, the same three an application's thread gets,
     * and the choice is not cosmetic: the foreground application is pinned to
     * the app core, so a driver doing real work there is a second runnable task
     * on the one core already busy.  A driver that takes milliseconds asks for
     * AG_THREAD_SYS_CORE.  `priority` at 5 or below cannot starve an
     * application; above that it can, and nothing in this build says so.
     */
    bool (*module_task)(void (*fn)(void *), void *arg, const char *name,
                        uint32_t stack, int priority, uint32_t flags);

    /*
     * ABI 0.70: is a converter clocking frames right now?
     *
     * Asked by anything that was about to touch the flash.  Every read, write
     * and erase of it switches the cache off for the whole chip - both cores,
     * instructions and data - so a file opened while sound is playing is
     * blocks of audio lost, and the program that lost them is never the one
     * that opened the file.
     *
     * It is a question and not a lock: the caller decides what to do about
     * it.  The page driver answers it by serving what it already has in
     * memory instead of asking the filesystem whether the file changed; a
     * logger answers it by keeping the line until later.  The system's own
     * refusal, when it is switched on, is `[flash] strict`.
     */
    bool (*audio_live)(void) AG_SINCE_71;

    /*
     * ABI 0.75: restart the board.  Does not return.  For an application that
     * has just installed an update of itself or of the system and has nobody at
     * a console to type `reboot` for it.
     */
    void (*reboot)(void) AG_SINCE_76;

    /*
     * ABI 0.75: install a system image fed piece by piece, into the spare app
     * slot (the bootloader keeps the running one until the new one is set to
     * boot).  For an image that arrives over a channel the caller already
     * trusts - the KVM relay pushes one down its own TLS connection - so there
     * is no URL and no second certificate to check.  begin returns NULL when the
     * partition table has no spare slot or the image would not fit; end
     * validates the image and, with `activate`, makes it the one that boots.
     * -AG_ENOSYS in a build without OTA.
     */
    void *(*ota_begin)(uint32_t size) AG_SINCE_76;
    ag_err_t (*ota_write)(void *h, const void *buf, size_t len) AG_SINCE_76;
    ag_err_t (*ota_end)(void *h, bool activate) AG_SINCE_76;
    void (*ota_abort)(void *h) AG_SINCE_76;

    /*
     * ABI 0.76: rewrite the "usbdisk" partition - the FAT volume a KVM dongle
     * shows the machine it is plugged into, with the agent on it - from an image
     * fed piece by piece, the same way as ota_*.  That partition and no other:
     * begin erases it (size must fit) and NULL means there is none.  The host
     * sees the new contents after the board restarts and re-enumerates.
     */
    void *(*disk_begin)(uint32_t size) AG_SINCE_76;
    ag_err_t (*disk_write)(void *h, const void *buf, size_t len) AG_SINCE_76;
    ag_err_t (*disk_end)(void *h) AG_SINCE_76;
} ag_sys_api_t;

/* ------------------------------------------------------------------------ */
/* mem - per-process allocator                                              */
/* ------------------------------------------------------------------------ */

enum ag_mem_caps {
    AG_MEM_DEFAULT = 0,      /* process arena (PSRAM when available)        */
    AG_MEM_FAST = 1u << 0,   /* internal SRAM, low latency                  */
    AG_MEM_DMA = 1u << 1,    /* DMA capable                                 */
    AG_MEM_EXEC = 1u << 2,   /* executable                                  */
    AG_MEM_ZERO = 1u << 3,   /* zero-initialised                            */
    AG_MEM_ALIGN32 = 1u << 4,/* 32-byte aligned (cache line)                */
};

typedef struct {
    size_t arena_total;
    size_t arena_free;
    size_t arena_largest;
    size_t fast_free;   /* internal SRAM available to this process          */
    size_t system_free; /* kernel-side free memory, informational           */
} ag_meminfo_t;

typedef struct ag_mem_api {
    uint32_t size;

    void *(*alloc)(size_t bytes);
    void *(*alloc_caps)(size_t bytes, uint32_t caps);
    void *(*realloc)(void *ptr, size_t bytes);
    void (*free)(void *ptr);
    size_t (*usable_size)(const void *ptr);
    void (*info)(ag_meminfo_t *out);
} ag_mem_api_t;

/* ------------------------------------------------------------------------ */
/* fs - virtual filesystem                                                  */
/* ------------------------------------------------------------------------ */

enum ag_open_flags {
    AG_O_RDONLY = 0,
    AG_O_WRONLY = 1u << 0,
    AG_O_RDWR = 1u << 1,
    AG_O_CREATE = 1u << 2,
    AG_O_TRUNC = 1u << 3,
    AG_O_APPEND = 1u << 4,
    AG_O_EXCL = 1u << 5,
};

enum ag_seek_whence { AG_SEEK_SET = 0, AG_SEEK_CUR = 1, AG_SEEK_END = 2 };

enum ag_file_attr {
    AG_A_DIR = 1u << 0,
    AG_A_READONLY = 1u << 1,
    AG_A_HIDDEN = 1u << 2,
    AG_A_SYSTEM = 1u << 3,
};

/*
 * How long a path and a name can be.  Part of the contract rather than a kernel
 * detail: an application that calls getcwd has to size a buffer, and guessing is
 * how buffers get overrun.
 */
#define AG_PATH_MAX 256
#define AG_NAME_MAX 64

typedef struct {
    uint64_t size;
    uint64_t mtime; /* unix seconds, 0 when unknown                         */
    uint32_t attr;  /* ag_file_attr bitmask                                 */
} ag_stat_t;

typedef struct {
    char       name[256];
    ag_stat_t  st;
} ag_dirent_t;

typedef struct {
    char     fs[8];   /* "fat", "lfs", "ram", "dev"                         */
    uint64_t total;
    uint64_t free;
    bool     read_only;
    bool     removable;
} ag_fsinfo_t;

typedef struct ag_fs_api {
    uint32_t size;

    ag_handle_t (*open)(const char *path, uint32_t flags);
    ag_err_t (*close)(ag_handle_t h);
    int32_t (*read)(ag_handle_t h, void *buf, size_t len);
    int32_t (*write)(ag_handle_t h, const void *buf, size_t len);
    int64_t (*seek)(ag_handle_t h, int64_t off, int whence);
    ag_err_t (*sync)(ag_handle_t h);
    ag_err_t (*truncate)(ag_handle_t h, uint64_t len);

    ag_err_t (*stat)(const char *path, ag_stat_t *out);
    ag_err_t (*unlink)(const char *path);
    ag_err_t (*rename)(const char *from, const char *to);
    ag_err_t (*mkdir)(const char *path);
    ag_err_t (*rmdir)(const char *path);

    ag_handle_t (*opendir)(const char *path);
    ag_err_t (*readdir)(ag_handle_t h, ag_dirent_t *out);
    ag_err_t (*closedir)(ag_handle_t h);

    ag_err_t (*getcwd)(char *buf, size_t len);
    ag_err_t (*chdir)(const char *path);

    ag_err_t (*mountinfo)(const char *mount, ag_fsinfo_t *out);

    /*
     * ABI 0.32: a file's bytes at an address, read only.
     *
     * For data that is too big to hold in memory and never changes: a cartridge,
     * a font, a table of impulse responses.  The bytes are staged into flash and
     * mapped where the processor's own cache fetches them, so the cost in memory
     * is nothing - which on a board with sixty kilobytes free is the difference
     * between running a half-megabyte cartridge and not.
     *
     * Read only.  Writing through the pointer faults; it does not change
     * anything and it does not touch the file.
     *
     * Not free and not lazy: map() copies the whole file into flash before it
     * returns, so it costs as long as writing that much flash and wears it a
     * little.  Worth it for something read a great many times, not for a
     * configuration file.  A second call after unmap copies again.
     *
     * -AG_ENFILE when too many mappings are live, -AG_ENOSPC when the flash area
     * cannot hold it, -AG_ENOSYS on a machine with nowhere to stage it.
     */
    ag_err_t (*map)(const char *path, const void **out, uint64_t *out_len);
    ag_err_t (*unmap)(const void *ptr);

    /*
     * ABI 0.77: the removable card let go (false) or mounted again (true), as
     * the shell's `eject` and `mount a:` do.  For an application that needs
     * the card's memory back once it has what it wanted from it - the Mega
     * Drive on the CYD, whose cartridge is staged into flash by map() and
     * whose machine does not fit beside the card's 44 KB.  -AG_ENODEV with no
     * card.
     */
    ag_err_t (*media)(bool present) AG_SINCE_77;
} ag_fs_api_t;

/* ------------------------------------------------------------------------ */
/* con - text console (multiplexed across UART / telnet / local display)    */
/* ------------------------------------------------------------------------ */

enum ag_color {
    AG_BLACK = 0, AG_BLUE, AG_GREEN, AG_CYAN,
    AG_RED, AG_MAGENTA, AG_BROWN, AG_LGRAY,
    AG_DGRAY, AG_LBLUE, AG_LGREEN, AG_LCYAN,
    AG_LRED, AG_LMAGENTA, AG_YELLOW, AG_WHITE,
};

/*
 * One cell of a text screen: the byte and its CGA attribute.
 *
 * Declared here rather than beside the display vtable that first needed it,
 * because the console reads its own screen back into these too (peek_row).
 */
typedef struct {
    uint8_t ch;
    uint8_t attr;
} ag_textcell_t;

/* Attribute byte, CGA-compatible layout: bg << 4 | fg. */
#define AG_ATTR(fg, bg) ((uint8_t)(((bg) << 4) | ((fg) & 0x0f)))

typedef struct {
    uint16_t cols;
    uint16_t rows;
    uint16_t cur_x;
    uint16_t cur_y;
    uint8_t  attr;
    bool     has_local_display;
    /*
     * ABI 0.42: how big one cell is, in the pixels a pointer event is measured
     * in.  Zero when there is no surface to measure against - a serial terminal
     * has no pixels at all and will never say how big its font is.
     *
     * Here because pointer events carry pixels (see AG_EV_POINTER_* below) and a
     * text application needs to get back to a column and a row.  It is a fact
     * about this console, published once, rather than a second coordinate
     * system: the console *is* a grid of cells - that is what ag_poke
     * addresses - while a pointer is a position on a surface.  Conflating the
     * two is what made touch land in the wrong place in graphical applications
     * for as long as it did.
     */
    uint16_t cell_w;
    uint16_t cell_h;
} ag_coninfo_t;

typedef struct ag_con_api {
    uint32_t size;

    int32_t (*write)(const char *buf, size_t len);
    int32_t (*puts)(const char *s);
    int32_t (*printf)(const char *fmt, ...);
    int32_t (*vprintf)(const char *fmt, va_list ap);

    /* Blocking read of one decoded character; < 0 on error. */
    int32_t (*getch)(void);
    /* Non-blocking: number of characters ready. */
    int32_t (*kbhit)(void);
    /* Blocking read of a line with basic editing; returns length. */
    int32_t (*readline)(char *buf, size_t len);

    void (*cls)(void);
    void (*gotoxy)(uint16_t x, uint16_t y);
    void (*set_attr)(uint8_t attr);
    void (*set_cursor)(bool visible);
    void (*info)(ag_coninfo_t *out);

    /* Direct text-cell access, DOS video-memory style. */
    void (*poke)(uint16_t x, uint16_t y, char ch, uint8_t attr);
    void (*fill)(uint16_t x, uint16_t y, uint16_t w, uint16_t h, char ch,
                 uint8_t attr);

    /*
     * The code page of the screen: 437, 866 or 1251.  A cell holds one byte, and
     * this says what that byte means - an application that draws Cyrillic has to
     * know which bytes to write, and one that ships its own box drawing has to
     * know whether the page has any.
     *
     * set_codepage returns -AG_EINVAL for a number the system does not know, and
     * changing the page does not rewrite what is already on the screen.
     */
    uint16_t (*codepage)(void);
    ag_err_t (*set_codepage)(uint16_t number);

    /*
     * Read the screen back, one row at a time (ABI 0.43).
     *
     * The console draws itself, on whatever it has: a framebuffer, a panel's
     * text cells, a serial terminal.  An application that wants to show the
     * console inside a window of its own - a desktop shell with a console
     * window in it - cannot use any of those; it needs the cells.
     *
     * A row rather than the whole screen, because the caller decides what to
     * keep: eighty cells is a hundred and sixty bytes, where a screen is two
     * kilobytes that a caller redrawing one changed line would throw away.
     *
     * Returns the number of cells written (never more than `max` or the
     * screen's width), or a negative error.  Refused for a process that is not
     * the console's - the same rule ag_poke follows, and for the same reason:
     * the console belongs to the foreground.
     */
    int32_t (*peek_row)(uint16_t row, ag_textcell_t *cells, uint16_t max);

    /*
     * The same, from the screen of a session slot that is not this one.
     *
     * For a window showing somebody else's prompt.  A slot with a shell of
     * its own (`prompt 2`) has a screen of its own, and that screen is
     * nowhere on the glass while a desktop is in front - reading it is the
     * only way to draw it.
     *
     * Slots are numbered from zero here, as they are everywhere inside the
     * system; the shell writes them from one because that is what the
     * Alt+digit on the keyboard says.
     */
    /* ABI 0.45. */
    int32_t (*peek_row_slot)(int slot, uint16_t row, ag_textcell_t *cells,
                             uint16_t max);

    /*
     * Where that screen's cursor is.
     *
     * A window drawing somebody else's prompt has no way to ask: coninfo
     * answers about the CALLER's console, so a window that drew a caret from
     * it would be drawing its own cursor on another screen's text - and one
     * that drew none, as this did first, shows a prompt with nothing
     * blinking in it, which does not look like a prompt at all.
     *
     * Zero on success; the coordinates are cells.
     */
    /* ABI 0.46. */
    int32_t (*cursor_of_slot)(int slot, uint16_t *x, uint16_t *y);

    /*
     * ABI 0.82: the console's own cable, as a pipe of bytes.
     *
     * wire_open takes the port the console talks over (UART0, or the native
     * USB) away from the console and gives it to the caller: nothing is
     * echoed, decoded, stopped by XOFF or drawn on it until wire_close.  The
     * screen, the keyboard and the network consoles go on as they were.
     * `baud` 0 leaves the speed alone.  One owner at a time, -AG_EBUSY for a
     * second one; when the owner ends, however it ends, the console has its
     * port back.
     *
     * Say what has to be said to the far end BEFORE opening, and let it be
     * drawn: what the console has not sent yet is not sent afterwards.
     *
     * wire_read waits up to `timeout_ms` for the first byte and returns what
     * there is, 0 for nothing.  The port's buffer is two kilobytes, and
     * writing to flash can hold up the interrupt that fills it: a protocol
     * that waits for an answer before it sends more loses nothing.
     */
    ag_err_t (*wire_open)(uint32_t baud) AG_SINCE_82;
    int32_t (*wire_read)(void *buf, size_t len, uint32_t timeout_ms) AG_SINCE_82;
    int32_t (*wire_write)(const void *buf, size_t len) AG_SINCE_82;
    ag_err_t (*wire_close)(void) AG_SINCE_82;
} ag_con_api_t;

/* ------------------------------------------------------------------------ */
/* inp - normalised input events                                            */
/* ------------------------------------------------------------------------ */

typedef enum {
    AG_EV_NONE = 0,
    AG_EV_KEY_DOWN,
    AG_EV_KEY_UP,
    AG_EV_CHAR,
    AG_EV_POINTER_DOWN,
    AG_EV_POINTER_UP,
    AG_EV_POINTER_MOVE,
    AG_EV_WHEEL,
    AG_EV_DEVICE_ADDED,
    AG_EV_DEVICE_REMOVED,
    AG_EV_MEDIA_INSERTED,
    AG_EV_MEDIA_REMOVED,
    AG_EV_FOCUS_GAINED,
    AG_EV_FOCUS_LOST,
    AG_EV_QUIT, /* supervisor politely asks the process to stop            */
} ag_event_type_t;

enum ag_keymod {
    AG_MOD_SHIFT = 1u << 0,
    AG_MOD_CTRL = 1u << 1,
    AG_MOD_ALT = 1u << 2,
    AG_MOD_GUI = 1u << 3,
    AG_MOD_CAPS = 1u << 4,
    AG_MOD_NUM = 1u << 5,
};

typedef struct {
    ag_event_type_t type;
    ag_time_t       ts;
    union {
        struct {
            uint16_t keycode; /* USB HID usage id, layout independent      */
            uint32_t unicode; /* 0 when the key produces no character      */
            uint16_t mods;
            bool     repeat;
        } key;
        struct {
            /*
             * Where, in the pixels of the surface an application draws into
             * (ABI 0.42).  Every source is scaled to that on the way in - a
             * mouse counts in pixels already, a touchscreen and a terminal
             * count in cells and the kernel multiplies.  A text application
             * divides by con->cell_w / cell_h to get its column and row.
             */
            int16_t  x, y;
            int16_t  dx, dy;
            uint8_t  buttons;
            uint8_t  slot; /* multi-touch finger index                     */
        } ptr;
        struct {
            char name[24];
        } dev;
    };
} ag_event_t;

/*
 * Button ids for inp->btn / btnp (level state, not edges).
 * Low six match the classic pad0/pad1 byte; PAUSE/QUIT are sys bits.
 * C..MODE live in the high byte of the 6-byte PADPUSH snapshot (ABI 0.11).
 */
enum ag_btn {
    AG_BTN_UP = 0,
    AG_BTN_DOWN = 1,
    AG_BTN_LEFT = 2,
    AG_BTN_RIGHT = 3,
    AG_BTN_B1 = 4, /* fire / A — sms.cfg pad0.b1 */
    AG_BTN_B2 = 5, /* B */
    AG_BTN_PAUSE = 6,
    AG_BTN_QUIT = 7,
    AG_BTN_C = 8,
    AG_BTN_START = 9,
    AG_BTN_X = 10,
    AG_BTN_Y = 11,
    AG_BTN_Z = 12,
    AG_BTN_MODE = 13,
};

typedef struct ag_inp_api {
    uint32_t size;

    /* timeout_ms: 0 = poll, UINT32_MAX = block forever. */
    bool (*poll)(ag_event_t *out, uint32_t timeout_ms);
    void (*flush)(void);
    bool (*key_pressed)(uint16_t keycode);
    uint16_t (*mods)(void);
    /*
     * Live pad byte from the input layer (HostFS PADPUSH today):
     * which 0=pad0, 1=pad1, 2=sys, 3=pad0hi, 4=pad1hi.
     * 0 if the snapshot is missing/stale.  Prefer btn()/btnp() from games.
     */
    uint32_t (*pad)(int which);
    /* Level button on pad 0: 1 if held.  Live pad when available, else sticky. */
    int32_t (*btn)(int id);
    /* Level button on pad 0 or 1 (ABI 0.11).  Same fallback rules as btn(). */
    int32_t (*btnp)(int pad, int id);
    /*
     * ABI 0.18: inject a fully-formed event into the same queue as poll().
     * Used by MOUSEVIRT.SYS (and later USB HID) for POINTER and WHEEL events.
     * Returns false if the queue is full or the event type is refused.
     */
    bool (*inject)(const ag_event_t *ev);

    /*
     * Hand an event to the prompt living in a session slot.
     *
     * There is one keyboard and it belongs to whoever is in front, so a
     * prompt behind a window never reads a character on its own: the
     * window in front reads them and passes them along.  That is the
     * whole of how a shell can live in a window while a desktop holds
     * the screen.
     *
     * False when that slot has no prompt of its own, or its queue is
     * full.
     */
    /* ABI 0.45. */
    bool (*post_to_slot)(int slot, const ag_event_t *ev);
} ag_inp_api_t;

/* ------------------------------------------------------------------------ */
/* gfx - framebuffer access to the local display                            */
/* ------------------------------------------------------------------------ */

typedef enum {
    AG_PIX_NONE = 0,
    AG_PIX_MONO1,    /* 1 bpp, packed                                      */
    AG_PIX_RGB565,
    AG_PIX_RGB565_BE,
    AG_PIX_RGB888,
    AG_PIX_ARGB8888, /* packed LE: B,G,R,A per pixel; blit() blends onto RGB565 */
} ag_pixfmt_t;

/*
 * Not a 0x00RRGGBB colour.  Pass as ag_gfx_text() bg to leave off-bits alone
 * (labels over skins / sprites).  0 still means opaque black.
 */
#define AG_GFX_TRANS 0xFFFFFFFFu

typedef struct {
    uint16_t    width;
    uint16_t    height;
    ag_pixfmt_t fmt;
    uint32_t    stride;    /* bytes per row                                */
    void       *fb;        /* NULL until acquired                          */
    bool        double_buf;
    bool        direct;    /* true when fb is scanned out without a flush  */
} ag_gfxinfo_t;

typedef struct {
    int16_t x;
    int16_t y;
} ag_point_t;

/* The two buffers of a panel scanned out by the chip (ABI 0.81, gfx->glass). */
typedef struct {
    void    *buf[2];
    uint16_t glass_w;
    uint16_t glass_h;
    uint8_t  turn;
} ag_glass_t;

/*
 * A rectangle of somebody else's pixels (ABI 0.30).
 *
 * The memory belongs to the caller and outlives the call; the driver reads from
 * it and returns.  Format is RGB565 in the machine's own byte order, which on
 * every part this runs on is little endian - a panel that wants the other order
 * swaps as it sends, because it is streaming the bytes anyway.
 *
 * `px` is the first pixel *of the rectangle*, not of the surface.
 *
 * That is worth being exact about, because the obvious alternative - the corner
 * of the whole picture, with x and y as an offset into it - quietly requires the
 * caller to hold the whole picture in memory.  A renderer that produces sixteen
 * rows at a time, which is what an emulator's scanline loop produces and what
 * fits on a machine like this, has no such corner to point at.  With the
 * rectangle's own origin it hands over the band it just filled and says where
 * on the screen it goes.
 *
 * Both the whole surface and the changed part are described, because a driver
 * cannot place the one without knowing the other: a screen 320 pixels wide
 * showing a surface of 160 has a choice to make about scale and margins, and it
 * has to make the same choice for every rectangle or the picture tears itself
 * apart.  So surf_w/surf_h are the picture, x/y/w/h are the part, and px is
 * where that part's pixels actually are.
 */
typedef struct {
    const void *px;     /* first pixel of the rectangle, RGB565              */
    uint32_t    stride; /* bytes between rows of px                          */
    uint16_t    surf_w; /* the whole picture, for placement                  */
    uint16_t    surf_h;
    uint16_t    x, y, w, h; /* where the rectangle is in it, and how big     */
} ag_blit_t;

typedef struct ag_gfx_api {
    uint32_t size;

    /* Take over the local display; text console is suspended on it. */
    ag_err_t (*acquire)(ag_gfxinfo_t *out);
    void (*release)(void);
    /* Push a dirty rectangle to the panel (no-op for `direct` displays). */
    void (*flush)(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
    void (*swap)(void); /* double buffered displays                        */

    void (*clear)(uint32_t color);
    void (*fill_rect)(int16_t x, int16_t y, uint16_t w, uint16_t h,
                      uint32_t color);
    void (*blit)(int16_t x, int16_t y, uint16_t w, uint16_t h, const void *src,
                 uint32_t src_stride, ag_pixfmt_t src_fmt);
    /* Built-in 8×16 font; returns advance in pixels.  bg=AG_GFX_TRANS: fg only. */
    int32_t (*text)(int16_t x, int16_t y, const char *s, uint32_t fg,
                    uint32_t bg);
    void (*backlight)(uint8_t percent);

    /* Soft-draw primitives (RGB colour 0x00RRGGBB). Require acquire. */
    void (*pixel)(int16_t x, int16_t y, uint32_t color);
    void (*line)(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                 uint32_t color);
    void (*circle)(int16_t cx, int16_t cy, uint16_t r, uint32_t color);
    void (*fill_circle)(int16_t cx, int16_t cy, uint16_t r, uint32_t color);
    /*
     * Stateful convex polygon (CC-friendly, no pointer args):
     * poly_begin → poly_vertex… → poly_fill / poly_stroke.
     */
    void (*poly_begin)(void);
    ag_err_t (*poly_vertex)(int16_t x, int16_t y);
    void (*poly_fill)(uint32_t color);
    void (*poly_stroke)(uint32_t color);
    void (*fill_convex)(const ag_point_t *pts, int32_t n, uint32_t color);
    void (*stroke_convex)(const ag_point_t *pts, int32_t n, uint32_t color);

    /* ABI 0.16: soft-draw clip + rectangles (RGB 0x00RRGGBB). Require acquire. */
    void (*clip)(int16_t x, int16_t y, uint16_t w, uint16_t h);
    void (*clip_reset)(void);
    void (*stroke_rect)(int16_t x, int16_t y, uint16_t w, uint16_t h,
                        uint32_t color);
    void (*fill_round_rect)(int16_t x, int16_t y, uint16_t w, uint16_t h,
                            uint16_t r, uint32_t color);

    /*
     * ABI 0.17: chroma-key blit.  Soft path supports RGB565 / RGB565_BE.
     * key_rgb is 0x00RRGGBB (same as fill colours); matching source pixels
     * are skipped.  Native one-shot; Argon CC uses blit_bind + blit_keyed
     * instead (call-arg limit).
     */
    void (*blit_key)(int16_t x, int16_t y, uint16_t w, uint16_t h,
                     const void *src, uint32_t src_stride, ag_pixfmt_t src_fmt,
                     uint32_t key_rgb);
    /*
     * Stateful RGB565 (LE) blit for CC: blit_bind → blit_copy / blit_keyed.
     * blit_keyed key is 0x00RRGGBB.
     */
    void (*blit_bind)(const void *src, uint32_t src_stride);
    void (*blit_copy)(int16_t x, int16_t y, uint16_t w, uint16_t h);
    void (*blit_keyed)(int16_t x, int16_t y, uint16_t w, uint16_t h,
                       uint32_t key_rgb);
    /*
     * ABI 0.25: 8×16 text in at most `w` pixels (one line; `\n` ends).
     * If the string is wider, the tail is replaced with "...".  Same fg/bg
     * / AG_GFX_TRANS rules as text().  Returns advance actually drawn.
     */
    int32_t (*text_fit)(int16_t x, int16_t y, uint16_t w, const char *s,
                        uint32_t fg, uint32_t bg);
    /*
     * ABI 0.26: source rectangle in the buffer from blit_bind (RGB565 LE).
     * blit_scaled stretches it nearest-neighbour into the dest rect.
     * blit_tiled repeats it (modulo) across the dest rect.
     */
    void (*blit_src_rect)(int16_t sx, int16_t sy, uint16_t sw, uint16_t sh);
    void (*blit_scaled)(int16_t dx, int16_t dy, uint16_t dw, uint16_t dh);
    void (*blit_tiled)(int16_t dx, int16_t dy, uint16_t dw, uint16_t dh);
    /*
     * UV in source pixels for the next poly_vertex.  poly_fill_tex fills the
     * convex polygon from the bound blit_src_rect: a quad is one bilinear map
     * (no triangle-fan seam); n!=4 is a fan of affine triangles.  Vertices
     * without poly_uv get a bounding-box map onto that rect.
     */
    void (*poly_uv)(int16_t u, int16_t v);
    void (*poly_fill_tex)(void);

    /*
     * ABI 0.31: the application's own pixels, straight onto the panel.
     *
     * acquire() hands out the system's framebuffer - one surface, shared by
     * every application, sized once at boot for all of them.  That is the right
     * arrangement until the surface is a fifth of all the memory there is: an
     * emulator with a 160x144 screen, sixteen kilobytes of video memory and a
     * cartridge to hold cannot pay for the system's surface as well as its own,
     * and the system's is the one it cannot use.
     *
     * So it may bring its own.  The caller owns the memory, says how big the
     * whole picture is and which part of it changed; the panel driver places
     * it, at whole-number scale, centred (see blit_rect in ag_display_ops_t).
     * Nothing is copied on the way - the pixels go from the caller's buffer to
     * the panel - so the buffer must not be a stack local that has gone by the
     * time this returns, and it does not return until they are sent.
     *
     * The display still has to be acquired: this says who owns the pixels, not
     * who owns the screen.  Where the system has no surface at all
     * ([display] driver = panel), acquire() still works and reports fb = NULL
     * with the panel's own size, and this is then the only way to draw.
     *
     * -AG_ENODEV when nothing can show it, -AG_EPERM when the display belongs
     * to somebody else.
     */
    ag_err_t (*present)(const ag_blit_t *b);

    /*
     * ABI 0.81: the glass itself, where the display is a panel the chip scans
     * out of two buffers of its own and there is no system picture
     * ([display] driver = panel on such a board).
     *
     * glass() fills *out once the display has been acquired; -AG_ENODEV where
     * there is no such panel.  buf[] are the two buffers, glass_w x glass_h
     * RGB565 each; with turn = 1 the application's picture (x, y) is glass
     * row x, column glass_w-1-y.
     *
     * glass_back() is the index of the buffer that may be drawn into, waiting
     * (up to two refreshes) until it is off the glass.  glass_show() puts it
     * on the glass between two frames and returns at once.  The buffer then
     * handed back by glass_back() is a frame behind: what changed in the
     * frame just shown has to be drawn into it again.
     */
    ag_err_t (*glass)(ag_glass_t *out);
    int32_t (*glass_back)(void);
    void (*glass_show)(void);
} ag_gfx_api_t;

/*
 * Class vtable for AG_DEV_INPUT devices that have to be asked (ABI 0.28).
 *
 * A touchscreen on a slow bus does not interrupt with an event; it holds a
 * voltage, and somebody has to read it.  So the kernel asks, from the console
 * tick it already runs, rather than each such driver keeping a task to sleep
 * and wake on a clock.  (When this was written a .SYS had no way to own a task
 * at all; since 0.48 it has - sys->module_task - and that is the right answer
 * for a driver whose work takes milliseconds.  A device that only needs looking
 * at ten times a second is still better served here.)
 *
 * poll() fills at most `max` events and returns how many, or a negative error.
 * Zero is the normal answer and must be cheap: it is called ten times a second
 * forever.  The events go into the same queue the terminal decoder feeds, so
 * nothing above can tell a finger from a mouse on the other end of a cable.
 *
 * Coordinates are console cells by default, like the terminal's mouse
 * reports, because what is on that kind of screen is the console - and a
 * driver written before ABI 0.44 says nothing about units, so cells is what
 * silence means.
 *
 * There is now something to point at, which is why the other convention
 * exists (0.44): the CYD runs a graphical shell on a panel with no system
 * framebuffer, and a touch controller that reports cells throws away eight
 * pixels in nine before anybody sees it.  Worse, the round trip has to agree
 * with the kernel about which grid - the console's, not the panel's - and
 * when it did not, the pointer sat below the stylus and the bottom of the
 * glass could not be pressed at all.  A driver that measures in pixels says
 * so and hands over pixels, and no grid is involved.
 *
 *   .units  AG_PTR_CELLS (0, and what an older driver means by saying
 *           nothing) or AG_PTR_PIXELS.
 *   .span_w Pixels across and down of whatever the driver measured against -
 *   .span_h its own glass.  The kernel scales that to the surface, so a touch
 *           panel and a screen of different sizes still agree.  Zero means
 *           "the same as the surface", which is the usual case.
 */
typedef struct ag_input_ops {
    uint32_t size;
    int32_t (*poll)(ag_handle_t h, ag_event_t *out, uint32_t max);
    /* ABI 0.44 */
    uint16_t units;
    uint16_t span_w;
    uint16_t span_h;
} ag_input_ops_t;

enum ag_ptr_units {
    AG_PTR_CELLS = 0,
    AG_PTR_PIXELS = 1,
};

/*
 * One cell of the text console: the byte on the screen and its colours, high
 * nibble background, low nibble foreground, as they have been since CGA.  What
 * the byte means is the code page's business (con->codepage).
 */
/*
 * Class vtable for AG_DEV_DISPLAY devices, returned by dev->ops(h).
 * Compact subset of ag_gfx_api_t keyed by the open handle — for drivers that
 * publish a panel as /dev/name rather than (or as well as) the global gfx
 * singleton.  Soft fb0 implements this; api->gfx remains the convenience path.
 */
typedef struct ag_display_ops {
    uint32_t size;

    /* Geometry/format without taking the display; out->fb is NULL. */
    ag_err_t (*info)(ag_handle_t h, ag_gfxinfo_t *out);
    ag_err_t (*acquire)(ag_handle_t h, ag_gfxinfo_t *out);
    void (*release)(ag_handle_t h);
    void (*flush)(ag_handle_t h, uint16_t x, uint16_t y, uint16_t w,
                  uint16_t hgt);
    void (*swap)(ag_handle_t h);

    /*
     * ABI 0.27: the console as characters rather than as pixels.
     *
     * A panel on a chip with no PSRAM does not get a framebuffer: 320x240 in
     * RGB565 is 150 KB, and the largest block of memory this class of board
     * has free is around a hundred.  The whole of acquire/flush/swap above
     * assumes a surface that does not exist there.  So the kernel sends the
     * console the other way - as the cells that changed - and the driver
     * turns them into pixels a row at a time, with a buffer the size of one
     * row of text and no more.
     *
     * The kernel calls these from the console tick, on the console task, with
     * `h` set to zero: it holds the device, not an open handle.  A driver that
     * has a framebuffer leaves all three NULL and gets the pixel path instead.
     *
     * text_info answers how many cells fit; the console is resized to that at
     * boot when the board asks for it.  text_row is called for rows that
     * changed, with `count` cells starting at column zero.  text_cursor moves
     * the caret and is called only when it has moved or blinked - it carries
     * the cell underneath, because a caret drawn as a blank would rub out the
     * character it is standing on and the driver has nowhere to look it up.
     */
    ag_err_t (*text_info)(ag_handle_t h, uint16_t *cols, uint16_t *rows);
    void (*text_row)(ag_handle_t h, uint16_t row, const ag_textcell_t *cells,
                     uint16_t count);
    void (*text_cursor)(ag_handle_t h, uint16_t col, uint16_t row,
                        ag_textcell_t under, bool visible);

    /*
     * ABI 0.30: pixels, for the same kind of panel as text_row above.
     *
     * acquire/flush/swap hand a driver a framebuffer it owns.  This is the
     * other way round and for the other kind of machine: the kernel owns the
     * surface - as large as its heap will bear, which here is a quarter of the
     * glass - and the driver is told which part of it changed.  The driver
     * decides how that surface lands on the panel; scaling it by a whole
     * number and centring what is left is what the one in tree does.
     *
     * Called on the task that flushed, with `h` zero and the device registry
     * held.  A driver with a framebuffer of its own leaves this NULL.
     *
     * Must not print, and neither must text_row or text_cursor above.  The
     * registry is held here, while the console task takes the console first
     * and the registry second - so a driver that reaches for the console from
     * inside one of these closes the ring and stops the machine.  A driver
     * with something to say says it from ag_driver_init.
     */
    void (*blit_rect)(ag_handle_t h, const ag_blit_t *b);

    /*
     * ABI 0.49: the console moved up, rather than every row of it changing.
     *
     * A scroll used to reach a panel as text_row for every row on the glass,
     * because that is what the screen model reported and it is true - each row
     * now holds different characters.  It is also the most expensive way to
     * say it.  Measured on the CYD: an application printing eleven lines a
     * second had the console sending each of them 23 times, 9.4 KB/s of an
     * 11.5 KB/s serial line, and over the phone link thirty rows of Wi-Fi
     * traffic per printed line.
     *
     * `lines` rows leave the top, the same number of blank rows arrive at the
     * bottom, and nothing else about the picture has changed.  A driver that
     * can move its own pixels - a memmove of a framebuffer, a hardware
     * scrolling region, a page moving its own rows - does that and then takes
     * the text_row calls that follow for the rows that genuinely changed.
     *
     * Optional, and its absence costs nothing but speed: a driver that leaves
     * it NULL is sent every row exactly as before.  Called on the console tick
     * with `h` zero and the registry held, before the text_row calls for the
     * same tick, and under the same rule as those - it must not print.
     */
    void (*text_scroll)(ag_handle_t h, uint16_t lines);

    /*
     * ABI 0.68: an application has taken the screen (true) or let it go
     * (false).
     *
     * A driver that only ever sees rectangles cannot tell an application's
     * picture from the console's: on a board with a framebuffer the console
     * reaches it as rectangles too.  A remote screen then has to guess which
     * one is in front, and guessing by time - "no picture for two seconds, so
     * it must be the console" - takes a still picture away from whoever is
     * looking at it.  Measured on the Audio Kit: the amplifier's panel showed
     * for two seconds and then turned into the console, while the amplifier
     * was running and holding the screen.
     *
     * Called with `h` zero from the task that acquired or released, after the
     * kernel's own state has changed.  Under the same rule as blit_rect: it
     * must not print and must not wait.
     */
    void (*held)(ag_handle_t h, bool held);
} ag_display_ops_t;

/* ------------------------------------------------------------------------ */
/* dev - device manager                                                     */
/* ------------------------------------------------------------------------ */

typedef enum {
    AG_DEV_ANY = 0,
    AG_DEV_BUS,
    AG_DEV_BLOCK,
    AG_DEV_CHAR,
    AG_DEV_DISPLAY,
    AG_DEV_INPUT,
    AG_DEV_SENSOR,
    AG_DEV_NET,
    AG_DEV_GPIO,
    AG_DEV_AUDIO,
    AG_DEV_STORAGE,
    AG_DEV_MOTOR,
    /*
     * ABI 0.49: the wire to another node of the same system.  Appended, so no
     * existing value moves - a class is a number in a .SYS built months ago.
     *
     * Not AG_DEV_NET and not AG_DEV_CHAR, and the difference is the point of
     * having it.  A net device reaches somebody else's machine over somebody
     * else's protocol; a char device is a stream with no idea what is in it.
     * This carries messages between two kernels that are halves of one system,
     * and what it has to know about them is which channel they belong to and
     * which deadline they have - see ag_link_ops_t.
     */
    AG_DEV_LINK,
    /*
     * ABI 0.70: something that processes a block of sound - a reverb, a
     * delay, a cabinet somebody else wrote.
     *
     * A class rather than a new kind of thing, because everything an effect
     * needs the device registry already does: a name, a list, an owner that
     * revokes it when the module goes, and a hold across a call so the code
     * cannot be unloaded while the audio thread is inside it.  It also means
     * an effect on the board next door is reachable the same way its devices
     * already are - the wire does not care that the device makes sound.
     */
    AG_DEV_FX,
} ag_dev_class_t;


enum ag_dev_flags {
    AG_DEVF_EXCLUSIVE = 1u << 0, /* one holder at a time; second open is EBUSY */
    AG_DEVF_HOTPLUG = 1u << 1,   /* can disappear while open                   */
    AG_DEVF_DMA = 1u << 2,       /* transfers can go straight to DMA memory    */
    AG_DEVF_READONLY = 1u << 3,  /* opening for writing fails with EROFS       */
    AG_DEVF_BUSY = 1u << 4,      /* reported by enumerate: somebody has it open */
};

/* Same width as the name field of ag_devinfo_t; a path component in /dev. */
#define AG_DEV_NAME_MAX 24

typedef struct {
    char           name[AG_DEV_NAME_MAX];
    char           driver[AG_DEV_NAME_MAX];
    ag_dev_class_t cls;
    uint32_t       flags;
} ag_devinfo_t;

/* AG_IOC_DISPLAY_SCAN: the caller sets `flags`, the driver fills the rest. */
#define AG_SCAN_STRIPS 1u /* from now on send 1:1 rectangles line by line of
                             the scan; until this is asked again without it */
typedef struct {
    uint16_t flags;
    uint16_t line;  /* 0: between two refreshes, or not known yet */
    uint16_t lines; /* in a whole refresh, with what is not on the glass */
    uint16_t along; /* 0: the lines are rows, from the top; 1: columns, from
                       the left - a portrait panel lying on its side */
} ag_scan_t;

/*
 * ioctl command numbers.  The class is in the high half, so a command meant for
 * a disk that reaches a sensor fails instead of meaning something else there.
 * AG_DEV_ANY commands are the ones every device answers.
 */
#define AG_IOC(cls, nr) ((uint32_t)(((uint32_t)(cls) << 16) | (uint16_t)(nr)))

enum ag_ioctl_cmd {
    AG_IOC_INFO = AG_IOC(AG_DEV_ANY, 1),  /* arg: ag_devinfo_t              */
    AG_IOC_RESET = AG_IOC(AG_DEV_ANY, 2), /* arg: NULL                      */
    AG_IOC_FLUSH = AG_IOC(AG_DEV_ANY, 3), /* arg: NULL                      */

    AG_IOC_GEOMETRY = AG_IOC(AG_DEV_STORAGE, 1), /* arg: ag_geometry_t      */

    /* PCM devices (/dev/pcmnull, loadable pcmvirt, …): arg ag_audio_fmt_t */
    /*
     * ABI 0.35: arg is a uint8_t, 0..100 - how bright the panel should be.
     * Zero means off, and off means as dark as this board can be made: on a
     * hand-held with a lit screen the backlight is the largest single load
     * there is, larger than the processor at full speed, so this is the one
     * call in the power path whose effect a person can see.
     *
     * A driver whose panel has no controllable light answers -AG_ENOTSUP,
     * which is not an error - it is the answer.
     */
    AG_IOC_DISPLAY_BACKLIGHT = AG_IOC(AG_DEV_DISPLAY, 1),

    /*
     * Optional: arg is a pointer to an int, non-zero to let the driver send
     * only the part of a rectangle that differs from what it believes the
     * screen already has.
     *
     * It exists to be turned *off*.  A driver at the end of a wire keeps a
     * record of the far end so that a screen which has not changed costs
     * nothing, and that record is the only piece of state in the whole path
     * that can be wrong: when it says the far end has a block it does not, the
     * picture stays wrong until some slow repair reaches it.  Turning the
     * trimming off sends every rectangle whole - one full screen is a quarter
     * of a second of a four megabaud line, and it cannot be wrong.  That is
     * the floor to measure everything else against, and the answer when a
     * picture is misbehaving and nobody knows whose fault it is.
     *
     * A driver that always sends everything anyway answers -AG_ENOTSUP, which
     * is not an error - it is the answer.
     */
    AG_IOC_DISPLAY_TRIM = AG_IOC(AG_DEV_DISPLAY, 2),

    /*
     * Optional: arg is an ag_scan_t - which line of the glass the panel is
     * showing now (31 Dec 2026).  A panel refreshes by its own clock, and a
     * picture written across the place it is showing is seen half old and half
     * new; at a rate that is nearly the panel's that seam crawls over the
     * screen.  A program that knows the line can keep behind it.
     *
     * Any driver that cannot tell answers -AG_ENOTSUP.
     */
    AG_IOC_DISPLAY_SCAN = AG_IOC(AG_DEV_DISPLAY, 3),

    AG_IOC_AUDIO_GETFMT = AG_IOC(AG_DEV_AUDIO, 1),
    AG_IOC_AUDIO_SETFMT = AG_IOC(AG_DEV_AUDIO, 2),
    /* Optional: arg ag_audio_stats_t (pcmvirt/pcmmix; pcmnull returns zeros). */
    AG_IOC_AUDIO_GETSTATS = AG_IOC(AG_DEV_AUDIO, 3),

    /*
     * The USB HID gadget (/dev/usbhid0): what the machine at the other end of
     * the cable makes of us.  arg: ag_usbhid_status_t.
     */
    AG_IOC_USBHID_STATUS = AG_IOC(AG_DEV_CHAR, 1),

    /*
     * The USB serial pipe (/dev/usbcdc0): whether the far machine has opened
     * it, and how much has gone each way.  arg: ag_usbcdc_status_t.
     */
    AG_IOC_USBCDC_STATUS = AG_IOC(AG_DEV_CHAR, 2),
    /*
     * Throw away what was written to /dev/usbcdc0 and the far machine has not
     * read yet (arg NULL).  Bytes for a machine whose port is closed wait in
     * the board; when the port opens again they arrive as if typed now - into
     * whatever is reading it then, a login or a root shell (20 Nov 2026).  A
     * program that forwards a client's bytes calls this when that client goes.
     * An older kernel answers -AG_ENOTSUP; one USB packet already handed to
     * the controller cannot be called back either way.
     */
    AG_IOC_USBCDC_DISCARD = AG_IOC(AG_DEV_CHAR, 3),
    /*
     * The largest block this converter can actually serve, in frames
     * (arg uint32_t).  Not a preference - a limit.
     *
     * It is here because the lack of it cost an afternoon.  A converter
     * holds a ring of a few DMA buffers; a read for more frames than half
     * that ring cannot be answered without blocking past the block it is
     * supposed to fill, so every block is born late however fast the
     * processing is.  On the A1S with a 128-frame ring and an application
     * asking for 256, the pedal spent 7.4 ms of an 11.6 ms block waiting,
     * reported 126% cpu with 48% of real work, and read as a board too slow
     * for the amplifier it was running.
     *
     * A driver that has no such limit - a file, a null sink - answers
     * -AG_ENOTSUP, which is not an error but the answer.
     */
    AG_IOC_AUDIO_GETPERIOD = AG_IOC(AG_DEV_AUDIO, 4),
    /*
     * The block this stream means to work in, in frames (arg uint32_t).
     *
     * Said before the first write, it decides how deep the converter cuts its
     * ring - two of this block, one playing while the next is filled.  Said
     * after, it takes the converter down and brings it back, the way a rate
     * change does, because a ring cannot be re-cut while DMA is walking it.
     *
     * A board may still refuse to spend that much DMA memory, so ask with
     * GETPERIOD afterwards and work in what came back rather than in what was
     * asked for.
     */
    AG_IOC_AUDIO_SETPERIOD = AG_IOC(AG_DEV_AUDIO, 5),
};

/* ------------------------------------------------------------------------ */
/* usbhid - the keyboard and mouse this board pretends to be                 */
/* ------------------------------------------------------------------------ */

/*
 * The other direction of USB.  Everywhere else in this system USB is a host
 * with a keyboard plugged into it; here the board is the keyboard, plugged into
 * somebody else's computer, and what an application writes to /dev/usbhid0 is
 * what that computer believes a person typed.
 *
 * Two interfaces, because they are two different promises:
 *
 *   AG_USBHID_KBD    boot keyboard, the fixed eight-byte report
 *   AG_USBHID_ABS    a pointer that names a position rather than a step
 *
 * The keyboard is a boot-protocol device on purpose.  A BIOS, a boot menu and a
 * bootloader speak boot protocol and nothing else, and the whole reason to be a
 * keyboard on a wire rather than a program on the far machine is to be able to
 * type where no program of ours can run.
 *
 * The pointer is the opposite trade and there is only one of it.  There used to
 * be a relative boot mouse beside this, and it went because the S3 has five
 * device IN endpoints and no more: the keyboard, the pointer, the serial pipe's
 * two, and the flash drive that carries the agent to the far machine are all
 * five.  What that costs is a mouse in a BIOS, which few have and fewer use;
 * what it buys is that the program the far machine needs is *on* the device.
 * A relative step is not lost - it is added to a remembered position and sent
 * as an absolute one (apps/common/kvm), which is what a phone's trackpad wants
 * anyway.
 *
 * Two is therefore a hole rather than a renumbering: a frame built by something
 * older must not quietly become a pointer report.
 *
 * A write is a whole number of AG_USBHID_FRAME-byte frames and returns how many
 * bytes it took, so a caller can send a chord and its release in one call.  A
 * frame naming an interface this build does not publish is refused rather than
 * dropped: silence and success look identical from the far end.
 */
typedef enum {
    AG_USBHID_KBD = 1,
    /* 2 was the relative boot mouse, removed in 0.45 - see above. */
    AG_USBHID_ABS = 3,
} ag_usbhid_kind_t;

#define AG_USBHID_FRAME 16u    /* one frame on the way to the device        */
#define AG_USBHID_DATA_MAX 14u /* the report inside it                      */

/* Report lengths, fixed by the descriptors the gadget publishes. */
#define AG_USBHID_KBD_LEN 8u /* mods, reserved, six key slots               */
#define AG_USBHID_ABS_LEN 6u /* buttons, x lo/hi, y lo/hi, wheel            */

/*
 * The absolute pointer's axes, full scale: a position is 0..AG_USBHID_ABS_MAX
 * across whatever screen the far machine turns out to have.
 */
#define AG_USBHID_ABS_MAX 32767

typedef struct {
    uint8_t kind; /* ag_usbhid_kind_t                                       */
    uint8_t len;  /* bytes of `data` that are the report                    */
    uint8_t data[AG_USBHID_DATA_MAX];
} ag_usbhid_frame_t;

typedef enum {
    AG_USBHID_OFF = 0,  /* the gadget is not running                        */
    AG_USBHID_ATTACHED, /* a cable with power on it, but nobody has asked   */
    AG_USBHID_READY,    /* configured: reports go somewhere                 */
} ag_usbhid_state_t;

typedef struct {
    uint32_t state;    /* ag_usbhid_state_t                                 */
    uint32_t sent;     /* reports handed to the endpoint since it came up   */
    uint32_t dropped;  /* reports refused because the endpoint was busy     */
    uint8_t  leds;     /* the host's lamps: bit0 num, bit1 caps, bit2 scroll */
    uint8_t  protocol; /* 0 the host asked for boot, 1 for report           */
    uint8_t  reserved[2];
} ag_usbhid_status_t;

/* ------------------------------------------------------------------------ */
/* usbcdc - the serial pipe back from the machine we are plugged into        */
/* ------------------------------------------------------------------------ */

/*
 * /dev/usbcdc0 is a byte stream to and from the computer at the other end of
 * the cable, and it exists for one reason: that computer will not send its
 * screen out over USB by itself (there is no USB display class - see
 * docs/14-usb-kvm.md), so the only way to a picture is a program running over
 * there, and that program needs a way to talk back down the same wire.
 *
 * It is a serial port and nothing more.  What goes over it is a stream of
 * messages this system does not interpret: the board reads them, finds their
 * boundaries and forwards them, and the pixels inside are decoded by the phone.
 * That is deliberate - an ESP32 that never touches a pixel costs no frame
 * buffer, no codec and no CPU, and the wire is the limit rather than we are.
 *
 * A CDC device on the far machine is a COM port with no driver to install:
 * Windows binds usbser.sys to it by class, and Linux and macOS give a tty.
 * That is the whole reason it is CDC rather than a vendor pipe.
 */
typedef enum {
    AG_USBCDC_OFF = 0,   /* the gadget is not running                       */
    AG_USBCDC_IDLE,      /* enumerated, but nobody has opened the port      */
    AG_USBCDC_OPEN,      /* a program over there has it open (DTR asserted) */
} ag_usbcdc_state_t;

typedef struct {
    uint32_t state; /* ag_usbcdc_state_t                                    */
    uint32_t rx;    /* bytes from the far machine since it came up          */
    uint32_t tx;    /* bytes to it                                          */
} ag_usbcdc_status_t;

/*
 * There is deliberately no "bytes lost" here.  A serial port cannot tell you:
 * when the receive buffer fills, the bytes are gone and nothing counted them.
 * What *can* be counted is a message that did not frame, and that belongs to
 * whoever owns the framing - see apps/common/kvm.
 */

typedef struct {
    uint32_t sector_size; /* smallest unit the media reads and writes      */
    uint64_t sectors;
} ag_geometry_t;

/*
 * Opaque here; the kernel's struct starts with the fields a driver needs, and
 * get_priv() is how a .SYS reaches the pointer it passed to add().  Built-in
 * drivers see the full struct through the kernel header.
 */
typedef struct ag_device ag_device_t;

/*
 * What a driver supplies for one device.  Any entry may be NULL; the registry
 * then answers -AG_ENOTSUP rather than crashing.  Called with the registry lock
 * held - do not call back into add/remove or the filesystem from here.
 */
typedef struct ag_dev_ops {
    ag_err_t (*open)(ag_device_t *dev, uint32_t flags);
    ag_err_t (*close)(ag_device_t *dev);
    int32_t (*read)(ag_device_t *dev, void *buf, size_t len, uint64_t off);
    int32_t (*write)(ag_device_t *dev, const void *buf, size_t len,
                     uint64_t off);
    ag_err_t (*ioctl)(ag_device_t *dev, uint32_t cmd, void *arg, size_t arglen);
    uint64_t (*size)(ag_device_t *dev);
    /*
     * ABI 0.22: optional per-open session.  When open_session is non-NULL the
     * filesystem open path uses these instead of open/close/read/write/ioctl,
     * so several holders can each keep private state (e.g. mixer client rings).
     * Older drivers leave these NULL and keep the classic single-state path.
     */
    ag_err_t (*open_session)(ag_device_t *dev, uint32_t flags, void **session);
    ag_err_t (*close_session)(ag_device_t *dev, void *session);
    int32_t (*read_session)(ag_device_t *dev, void *session, void *buf,
                            size_t len, uint64_t off);
    int32_t (*write_session)(ag_device_t *dev, void *session, const void *buf,
                             size_t len, uint64_t off);
    ag_err_t (*ioctl_session)(ag_device_t *dev, void *session, uint32_t cmd,
                              void *arg, size_t arglen);
} ag_dev_ops_t;

/*
 * What an effect does, published as class_ops on an AG_DEV_FX device.
 *
 * In place, interleaved 16-bit, because that is what every sink and source in
 * this system already carries and a conversion at each end would cost more
 * than most effects do.
 *
 * `prepare` is told the rate and the largest block it will be handed, so an
 * effect that needs memory takes it once and never between two blocks.  It
 * may be called again when either changes.  `process` is called from an audio
 * thread with a deadline: it must not allocate, must not log, and must not
 * block.  `reset` drops whatever is ringing - a delay line, a tail - without
 * giving the memory back.
 */
typedef struct ag_fx_ops {
    uint32_t size;
    ag_err_t (*prepare)(ag_device_t *dev, uint32_t rate, uint32_t max_frames,
                        uint8_t channels);
    ag_err_t (*process)(ag_device_t *dev, int16_t *buf, uint32_t frames);
    void (*reset)(ag_device_t *dev);
    /*
     * One number a person can turn, 0..100, and what it is called.  An effect
     * with nothing to adjust leaves both out; one with more than a single
     * control is a job for a later ABI, and saying so here is cheaper than
     * pretending this covers it.
     */
    ag_err_t (*set_amount)(ag_device_t *dev, uint8_t percent);
    const char *(*amount_name)(ag_device_t *dev);
} ag_fx_ops_t;


/*
 * How a .SYS publishes a device from ag_driver_init.  The owner is filled in by
 * the loader: unload of that module revokes everything it added.  add() outside
 * of ag_driver_init is refused - an ordinary application is not a driver.
 */
typedef struct {
    const char         *name;   /* required, unique, no path separators     */
    const char         *driver; /* who implements it, for `dev` and the log */
    ag_dev_class_t      cls;
    uint32_t            flags;
    const ag_dev_ops_t *ops;
    const void         *class_ops;
    void               *priv;
} ag_dev_add_t;

/* ------------------------------------------------------------------------ */
/* link - the wire to another node of the same system (ABI 0.49)            */
/* ------------------------------------------------------------------------ */
/*
 * Class vtable for an AG_DEV_LINK device: the second live dev->ops class after
 * ag_net_ops_t, and published the same way, as class_ops in ag_dev_add.
 *
 * WHAT IT CARRIES, and why it is messages rather than bytes.  A cluster's wire
 * has to hold a screen, a sound card, a file being read and the control traffic
 * that starts a process, all at once and with different deadlines.  A byte
 * stream cannot express that: by the time the bytes are on the wire the thing
 * that knew which were urgent is gone.  So the unit here is a message with a
 * channel and a service class, and the driver underneath decides the order.
 *
 * THE CLASSES are apps/common/nlink's, and the reasoning is written out there
 * rather than repeated: CONTROL is small, prompt and reliable; STREAM has a
 * reserved rate and is dropped rather than delayed, because a retransmitted
 * audio frame arrives after the moment it was for; BULK is reliable, windowed
 * and may wait as long as necessary, and it is the class that pays for the
 * other two being bounded.
 *
 * A CHANNEL is one conversation - a remote device, one process's console, one
 * file being read.  Channels are independent: a stalled one does not hold up
 * the others.  Channel 0 is the link talking about itself.
 *
 * PUMPING.  recv() may be given a timeout, and while it waits it is what drives
 * the link: a loadable driver has no task of its own (api->task->create refuses
 * one - a thread must belong to a process that can be made to end, and a driver
 * is not that), so the wire advances on the caller's task.  That is the same
 * bind HostFS and the external radio are in.  It is enough while somebody is
 * asking; it is not enough for a node that must hear an unsolicited request
 * with nobody calling in, and closing that gap is a service task the ABI does
 * not have yet.
 */
/* What the link has carried and what it cost.  Counters rather than rates: a
 * rate is a property of the moment it was taken, and these are meant to be
 * compared across a run. */
typedef struct ag_link_stats {
    uint32_t sent;        /* frames put on the wire, retransmissions included */
    uint32_t retransmits; /* of those, ones that had been sent before         */
    uint32_t received;    /* frames accepted and delivered, in order          */
    uint32_t gaps;        /* frames discarded because one ahead of them was lost */
    uint32_t dups;        /* frames already had: an acknowledgement was lost     */
    uint32_t bad;         /* frames whose header or payload did not check out    */
    /*
     * Frames that carried nothing but an acknowledgement, sent because the
     * wire was idle and something was owed.  Counted apart from `sent`: they
     * are real frames and real bytes, and they are not work anybody asked for,
     * so adding them to the same number would make a quiet link look busy.
     */
    uint32_t acks;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    /*
     * The retransmission timeout in use, in milliseconds, and the smoothed
     * round trip it was computed from.  Measured, not configured (ABI 0.51).
     *
     * Here because without them a retransmit count cannot be interpreted.
     * Frames going out twice with nothing lost, nothing corrupt and nothing
     * duplicated means the acknowledgement arrived after the timeout, not that
     * the wire dropped anything - and those have opposite cures.  The pair of
     * numbers is what tells them apart at a glance.
     *
     * Zero srtt means nothing has been measured yet: every frame so far went
     * out more than once, or none has been acknowledged.
     */
    uint32_t rto_ms;
    uint32_t srtt_ms;
    /*
     * Messages this end refused because its receive queue had no room for them,
     * and the peer kept ownership: it will send them again, so under load a
     * non-zero count here is NORMAL and is not a fault.  It is back-pressure
     * arriving a layer later than would have been free.
     *
     * The fault it can show is a climb with a peer that is not sending much:
     * then the queue is not being drained, and the number says so before
     * anything above notices that it has stopped hearing.
     *
     * ABI 0.57.
     */
    uint32_t rx_refused;
    /*
     * Messages thrown away instead of acknowledged.  STREAM only, and there it
     * is the class working as designed - STREAM drops rather than blocks, and
     * nobody asks the peer to send it again.  So for STREAM this is NOT a fault.
     *
     * For any class that promises delivery it is permanent loss, and it is the
     * counter this pair was added for: a message read off the wire, counted as
     * received and then dropped is loss that every other number here reports as
     * success.  Non-zero there is the fault, and it is the one to chase.
     *
     * The two are apart because their cures are opposite: refused messages come
     * back, dropped ones do not.
     *
     * ABI 0.57.  Zeroed by the caller before the driver is asked (see the note
     * at 0.57), so a driver built before this leaves zeros and not garbage.
     */
    uint32_t rx_dropped;
} ag_link_stats_t;

/*
 * What this wire IS, as opposed to what it has done (ABI 0.52).
 *
 * Written because the wire is going to be replaced and everything above it had
 * the UART's numbers built in.  The tree holds 232-byte payloads in four
 * different files, timeouts sized for 400 KB/s, and a window chosen for a
 * millisecond of round trip; on a quad SPI at 40 MHz every one of those is
 * wrong by an order of magnitude in a different direction, and a driver that
 * had to satisfy them all would be a fast wire pretending to be a slow one.
 *
 * So the driver states its own shape and the layers above ask.  Three numbers
 * are enough for every decision they actually make: how much to put in one
 * message, how long to wait before calling it lost, and whether a block of
 * work is worth sending away at all.
 *
 * `bytes_per_sec` is the PAYLOAD rate, after framing and after whatever the
 * line loses - the number an application can divide a block size by and get a
 * time.  For the hand-soldered UART at 16 Mbaud that is 1 132 730 and not
 * 1 599 966: a quarter of the frames arrive corrupt and are sent again, and a
 * caller told the line rate would plan against bandwidth that does not exist.
 *
 * `rtt_us` is the driver's own estimate for a SMALL message and back, to be
 * used before anything has been measured; once traffic is flowing, srtt_ms in
 * the stats above is the better number and supersedes it.
 */
typedef struct ag_link_info {
    uint32_t mtu;           /* largest payload one send() will accept       */
    uint32_t bytes_per_sec; /* sustained payload rate, both ends counted once */
    uint32_t rtt_us;        /* small message there and back, unloaded       */
    char     wire[16];      /* "uart", "spi", "spi-quad", "par8"...         */
} ag_link_info_t;

/*
 * The service classes, and they are apps/common/nlink's NL_CLS_* under another
 * name and with deliberately the same numbers.
 *
 * Two names for one set because the two must not depend on each other: the ABI
 * cannot include a driver's private header, and nlink is written to know
 * nothing of ArgonOS so that its whole codec can be tested on a development
 * machine.  So they are mirrored, exactly as the Wi-Fi security and link-state
 * enums mirror the port's - and as there, renumbering one alone silently
 * mislabels everything that crosses.
 */
enum ag_link_class {
    AG_LINK_CONTROL = 0, /* small, prompt, reliable - a spawn, a device call  */
    AG_LINK_STREAM = 1,  /* reserved rate, dropped rather than delayed        */
    AG_LINK_BULK = 2,    /* reliable, windowed, may wait as long as it must   */
    /*
     * Reliable, and only on what the others leave (27 Sep 2026): a file sent
     * beside a picture and sound.  Behind every other class on every board it
     * crosses, and windowed from end to end - a sender has at most a few
     * kilobytes of it unanswered - so it can fill no queue on the way.  A
     * driver built before it refuses it as a class it does not know.
     */
    AG_LINK_BACKGROUND = 3,
    AG_LINK_CLASSES = 4,
};

/*
 * Where a message is going, where it came from, and how it is travelling
 * (ABI 0.54) - the three things about it that are not its channel and not its
 * bytes.
 *
 * `dst` is a node NAME as a number, and the kernel is the only thing that
 * knows how a name becomes one; a driver neither hashes nor interprets either
 * field, it stamps what it is given on the way out and reports what it read on
 * the way in.  Zero means "whoever is reading this", which is what every frame
 * meant before a board had a neighbour it could not reach directly, so a driver
 * that has never heard of addressing and stamps zeros is doing the old thing
 * rather than a wrong one.
 *
 * `src` must survive a relay UNCHANGED.  It is the node that wrote the
 * message, not the board that last put it on a wire, and it is what the
 * receiver addresses its answer to; a middle board that stamped itself would
 * have every answer arrive at the middle.
 */
typedef struct ag_link_addr {
    uint16_t dst; /* node it is for, 0 = whoever is reading it             */
    uint16_t src; /* node that sent it, same encoding, 0 = not stated      */
    uint8_t  cls; /* ag_link_class it travels in                          */
    uint8_t  rsv;
    /* ABI 0.67: how long it may wait to go out, in ms, said by its sender (0:
     * at once).  A driver passes it to its wire (AG_SPILINK_BUDGET) and does
     * not look at it otherwise: what goes first is the wire's business, and
     * what the bytes are is nobody's below the sender. */
    uint16_t budget_ms;
} ag_link_addr_t;

typedef struct ag_link_ops {
    uint32_t size;

    /* Bring the wire up.  Idempotent. */
    ag_err_t (*start)(ag_device_t *dev);
    /* Has anything been heard from the far end. */
    bool (*up)(ag_device_t *dev);

    /*
     * Queue one message.  Returns the bytes accepted, or -AG_EAGAIN when the
     * window for that class is full - which is back-pressure and not an error:
     * try again after pumping.  A message longer than the driver's limit is
     * refused rather than split, because only the caller knows where its own
     * message boundaries are.
     *
     * Unaddressed: this is the entry a kernel from before 0.54 knows, and a
     * frame queued through it is meant for whoever is reading it.  Use send_a
     * where it is there.
     */
    int32_t (*send)(ag_device_t *dev, uint8_t chan, uint8_t cls,
                    const void *buf, size_t len);

    /*
     * Take one message that has arrived, waiting up to timeout_ms for one.
     * Fills *chan with the channel it came in on.  Returns its length, or
     * -AG_EAGAIN when nothing arrived in time.  Pumps the wire while it waits.
     */
    int32_t (*recv)(ag_device_t *dev, uint8_t *chan, void *buf, size_t max,
                    uint32_t timeout_ms);

    /* Advance the link without wanting anything: what a caller with nothing to
     * say does so the far end is still heard.  Same as recv with no buffer. */
    void (*poll)(ag_device_t *dev, uint32_t ms);

    /*
     * Counters.  Written to be read by a person: a link that is working and a
     * link that is working hard look identical from throughput alone, and the
     * retransmit count is the difference.
     */
    ag_err_t (*stats)(ag_device_t *dev, ag_link_stats_t *out);

    /*
     * ABI 0.52: the wire's own shape - see ag_link_info_t.  NULL on a driver
     * built before it, and the caller then assumes the conservative pair (232
     * bytes, 400 KB/s), which is what this tree's UART actually gives.
     */
    ag_err_t (*info)(ag_device_t *dev, ag_link_info_t *out);

    /*
     * ABI 0.54: the same two calls, with the addressing - see ag_link_addr_t.
     *
     * `to` is stamped on every frame the message becomes, and is copied rather
     * than kept by pointer: the frame goes out on a later call than the one
     * that queued it.  `from` is filled with what the arriving frames carried,
     * so the layer above can tell a message for this board from one to relay,
     * and can address an answer to whoever actually sent it.
     *
     * NULL on a driver built before this one, and the pair is APPENDED rather
     * than substituted on purpose - see the 0.54 note at the top.  A kernel
     * that finds them missing refuses the device with one line saying the
     * driver predates addressing, because the alternative is quiet: the board
     * would deliver every relayed frame to itself.
     */
    int32_t (*send_a)(ag_device_t *dev, uint8_t chan, const void *buf, size_t len,
                      const ag_link_addr_t *to);
    int32_t (*recv_a)(ag_device_t *dev, uint8_t *chan, void *buf, size_t max,
                      uint32_t timeout_ms, ag_link_addr_t *from);
} ag_link_ops_t;


/*
 * What matched when the module was loaded by probe, not by an explicit
 * `drv load`.  NULL outside ag_driver_init, and NULL for a forced load.
 * The driver uses bus/addr to talk to the chip; when has_id is set the kernel
 * already checked the ID register before loading, so the match is real.
 */
typedef struct {
    int     bus;    /* I2C bus number as in BOARD.CFG / io             */
    uint8_t addr;   /* 7-bit address that answered                     */
    bool    has_id; /* kernel verified id_reg reads as id_val          */
    uint8_t id_reg;
    uint8_t id_val;
} ag_probe_hint_t;

/*
 * A device is a byte addressable object with a name, and the handle carries the
 * position - so fs->read, fs->write and fs->seek work on "/dev/sd0" exactly as
 * they do on a file, and `copy` needs no special case for a device.  This
 * sub-table is the other way in: it opens by bare name, and it carries the two
 * things a file has no room for, ioctl and the class vtable.
 *
 * 0.6 appended add / remove / get_priv for loadable drivers.
 * 0.7 appended probe_hint for probe-driven loads.
 */
typedef struct ag_dev_api {
    uint32_t size;

    /* Iterate devices; index from 0 until AG_ENOENT. */
    ag_err_t (*enumerate)(uint32_t index, ag_dev_class_t filter,
                          ag_devinfo_t *out);
    ag_handle_t (*open)(const char *name);
    ag_err_t (*close)(ag_handle_t h);
    int32_t (*read)(ag_handle_t h, void *buf, size_t len);
    int32_t (*write)(ag_handle_t h, const void *buf, size_t len);
    ag_err_t (*ioctl)(ag_handle_t h, uint32_t cmd, void *arg, size_t arglen);
    /* Class specific operations table, or NULL. */
    const void *(*ops)(ag_handle_t h);

    /* Publish / withdraw a device.  Only legal inside ag_driver_init. */
    ag_err_t (*add)(const ag_dev_add_t *desc);
    ag_err_t (*remove)(const char *name);
    /* The priv pointer the driver passed to add(), for use inside ops. */
    void *(*get_priv)(ag_device_t *dev);

    /* Bus/address that matched, or NULL when this load was not from probe. */
    const ag_probe_hint_t *(*probe_hint)(void);
} ag_dev_api_t;

/* ------------------------------------------------------------------------ */
/* io - direct hardware access (full trust, DOS style)                      */
/* ------------------------------------------------------------------------ */

enum ag_gpio_mode {
    AG_GPIO_IN = 0,
    AG_GPIO_OUT,
    AG_GPIO_OUT_OD,
    AG_GPIO_IN_PULLUP,
    AG_GPIO_IN_PULLDOWN,
};

enum ag_gpio_edge { AG_EDGE_RISING = 1, AG_EDGE_FALLING = 2, AG_EDGE_BOTH = 3 };

typedef void (*ag_isr_fn)(void *arg);

/*
 * What one SPI slave link has done (ABI 0.57).  Read with io->spi_link_stats
 * while the link is RUNNING, which is the point of it.
 *
 * The service already kept these numbers and printed them at close, and that
 * was the wrong instrument: the first hardware round in which the slave wedged
 * printed nothing at all, because nothing got far enough to close the link.  A
 * fault that has to be shut down before it can be seen is a fault nobody sees,
 * so the same counters are readable at any time - a driver can print them from
 * its own listener loop, and the shell can ask.
 *
 * A reader can tell a working link from a wedged one without knowing anything
 * about SPI:
 *
 *   blocks_clocked stops moving, or never moved  ->  the peer is not clocking
 *                                                    this end, or the pool of
 *                                                    armed transactions is
 *                                                    stuck and a recovery is
 *                                                    due;
 *   timeouts and stalls rise                     ->  the wire is quiet for
 *                                                    whole seconds at a time;
 *   recoveries rises                             ->  the link has rebuilt
 *                                                    itself; a rising count is
 *                                                    a wire problem, not a
 *                                                    service problem;
 *   blocks_unarmed non-zero                      ->  a block completed with
 *                                                    nothing armed, which the
 *                                                    service exists to prevent;
 *   errors / last_error                          ->  the port refused a call.
 *
 * `open` and `task_stuck` say whether the service is there at all: a closed
 * link answers with everything zero and open == false, and task_stuck means a
 * teardown could not stop the task and nothing was freed.
 */
typedef struct {
    uint32_t blocks_clocked; /* transactions the peer completed            */
    uint32_t blocks_data;    /* of those, the ones that carried real bytes */
    uint32_t blocks_unarmed; /* completed with nothing of ours armed       */
    uint32_t bytes_dropped;  /* received bytes with no room in the RX ring */
    uint32_t timeouts;       /* reaps that found no block waiting          */
    uint32_t stalls;         /* whole quiet windows with nothing clocked   */
    uint32_t recoveries;     /* times the slave interface was rebuilt      */
    uint32_t errors;         /* arm/reap failures, last_error is the first */
    ag_err_t last_error;
    bool     open;           /* the service is up and its task is running  */
    bool     task_stuck;     /* a teardown could not stop the task         */
    /* ABI 0.60, framed links only: */
    uint32_t frames_bad;     /* clocked frames with no header in them      */
    uint32_t seq_gaps;       /* frames of the peer's that never arrived    */
    uint32_t wire_us;        /* master: time inside transfers, in total    */
    uint32_t loop_us;        /* master: time of whole passes, in total     */
    uint32_t reorders;       /* slave: blocks back out of the armed order  */
    uint32_t short_frames;   /* slave: frames the master clocked short     */
    uint32_t rewinds;        /* times this end went back and sent again    */
    uint32_t naks;           /* times this end asked the other to          */
    uint32_t starve_data;    /* frames sent empty: nothing unsent to send  */
    uint32_t starve_credit;  /* frames sent empty: data, but no room/window*/
    uint32_t frame;          /* the frame both ends agreed on, 0 not yet   */
    uint32_t peer_restarts;  /* times the other end started a new session  */
} ag_spilink_stats_t;

/* uart_link_open (ABI 0.61): by the UART's DMA (UHCI) rather than through
 * its driver - the S3, the C3, the C6; not the ESP32, not the emulator.  The
 * wire's configuration says which. */
#define AG_UARTLINK_DMA 16u
/* ... and the receive never stopped: a ring of descriptors the DMA goes round
 * (the port's own, not IDF's receive, which stops at every pause) */
#define AG_UARTLINK_RING 32u

/* spi_link_open2 flags (ABI 0.60). */
#define AG_SPILINK_MASTER 1u /* this end holds the clock                   */
#define AG_SPILINK_FRAMED 2u /* transactions carry a header: see spilink.c */
/* test only: (N << 8) drops every Nth data frame on arrival, to prove the
 * link sends it again */
#define AG_SPILINK_DROP(n) (((uint32_t)(n) & 0xFFu) << 8)
/* open2: the link carries numbered BLOCKS (spi_link_send / spi_link_recv)
 * rather than bytes */
#define AG_SPILINK_BLOCKS 4u
/* spi_link_send: send this block again if it is lost or damaged */
#define AG_SPILINK_RELIABLE 1u
/*
 * ... and (26 Sep 2026, kernels before ignore them) take it only if all of it
 * fits now, answering -AG_EAGAIN at once otherwise - so a writer waiting for
 * room holds nothing while it waits; and YIELD: only if room is left after it
 * for another writer's message, a third of the transmit ring.  Bulk yields,
 * so sound and control never wait behind a picture or a file.
 */
#define AG_SPILINK_WHOLE    2u
#define AG_SPILINK_YIELD    4u
/*
 * With WHOLE (ABI 0.66): only into a wire with nothing waiting to go - every
 * byte already in its ring sent at least once - or -AG_EAGAIN.  A wire sends
 * its ring in order, so a file written at the rate the ring takes it put a
 * picture behind a window of it on every hop; background written this way
 * waits for the wire to be idle, and what comes after waits behind one block
 * of it at most.
 */
#define AG_SPILINK_IDLE     8u
/*
 * With WHOLE (ABI 0.67): how long this block may wait to go out, in ms.  A
 * wire that has room to hold blocks back sends the one due soonest first -
 * a block of 10 ms goes ahead of a block of 100 queued before it - and one
 * that has not sends in order, a block of more than WL_YIELD_BUDGET_MS
 * leaving room behind it as YIELD does.  0 is at once.
 */
#define AG_SPILINK_BUDGET(ms)     (((uint32_t)((ms) > 0xFFFFu ? 0xFFFFu : (ms))) << 16)
#define AG_SPILINK_BUDGET_OF(flags) ((uint32_t)(flags) >> 16)
/* ag_spilink_block_t.flags: blocks no..last were lost and not sent again */
#define AG_SPILINK_LOST 0x80u

typedef struct {
    uint16_t no;    /* the block's number, counted by the sender from 0 */
    uint16_t last;  /* LOST: the last of the blocks lost; else == no     */
    uint8_t  flags; /* AG_SPILINK_RELIABLE as sent, or AG_SPILINK_LOST   */
    uint8_t  rsv[3];
} ag_spilink_block_t;

/*
 * One step of ag_io_api_t.i2c_steps: wlen bytes written to the chip, then
 * rlen read back into rbuf.  Either length may be 0; wlen at most
 * AG_I2C_STEP_WMAX.
 */
#define AG_I2C_STEP_WMAX 15u
typedef struct {
    const uint8_t *wbuf;
    uint8_t       *rbuf;
    uint8_t        wlen;
    uint8_t        rlen;
    uint8_t        rsv[2];
} ag_i2c_step_t;

typedef struct ag_io_api {
    uint32_t size;

    ag_err_t (*gpio_config)(int pin, int mode);
    void (*gpio_write)(int pin, int level);
    int (*gpio_read)(int pin);
    ag_err_t (*gpio_isr)(int pin, int edge, ag_isr_fn fn, void *arg);
    ag_err_t (*gpio_isr_clear)(int pin);

    ag_err_t (*i2c_write)(int bus, uint8_t addr, const void *buf, size_t len,
                          uint32_t timeout_ms);
    ag_err_t (*i2c_read)(int bus, uint8_t addr, void *buf, size_t len,
                         uint32_t timeout_ms);
    ag_err_t (*i2c_wrrd)(int bus, uint8_t addr, const void *wbuf, size_t wlen,
                         void *rbuf, size_t rlen, uint32_t timeout_ms);
    ag_err_t (*i2c_probe)(int bus, uint8_t addr);

    ag_err_t (*spi_xfer)(int bus, int cs, const void *tx, void *rx, size_t len);

    int32_t (*uart_write)(int port, const void *buf, size_t len);
    int32_t (*uart_read)(int port, void *buf, size_t len, uint32_t timeout_ms);
    ag_err_t (*uart_config)(int port, uint32_t baud, int databits, int parity,
                            int stopbits);

    int32_t (*adc_read)(int channel);
    ag_err_t (*pwm_config)(int pin, uint32_t freq_hz, uint8_t resolution_bits);
    ag_err_t (*pwm_set)(int pin, uint32_t duty);

    /*
     * ABI 0.29: the clock for one chip select, overriding the bus speed from
     * BOARD.CFG.  A bus is a set of wires and the chips on it rarely agree
     * about speed: this board's panel takes 40 MHz and the touch controller
     * sharing those same three wires stops answering above about two.  Set it
     * once, before the first transfer to that chip.
     */
    ag_err_t (*spi_config)(int bus, int cs, uint32_t khz);

    /*
     * ABI 0.44: the same port, driven by the UART's own DMA.
     *
     * uart_write is a thread copying into a ring and waking whenever the
     * peripheral has room, which is right for a console and wrong for a
     * picture: a hundred and fifty kilobytes a frame is eighty wake-ups, and
     * on a busy board that left the wire half idle - 172 KB/s carried of a
     * possible 400 while a game ran.  dma_write hands the buffer to the
     * hardware once and returns when the last byte has gone.
     *
     * dma_ready says whether this chip and port can: the original ESP32 and
     * the S2 have no UHCI, and a caller must keep the ordinary write for them.
     * The buffer may be in extended memory where the hardware allows it, but
     * alignment is checked and refused rather than worked around - -AG_EINVAL
     * means "give me an aligned buffer", not "it did not work".
     *
     * The two are different masters of one transmitter: do not have a write
     * in flight on the same port when this is called.
     */
    /*
     * Wait until everything given to this port has left it.  Not a flush -
     * that word is taken by the call that throws away what has *arrived* -
     * but the handover between the two masters of one transmitter: whoever
     * mixes uart_write with uart_dma_write calls this in between.
     */
    ag_err_t (*uart_tx_wait)(int port, uint32_t timeout_ms);
    bool (*uart_dma_ready)(int port);
    int32_t (*uart_dma_write)(int port, const void *buf, size_t len);

    /*
     * The same in two halves, for a caller with more than one thing to send:
     * submit hands a buffer to the hardware and returns, drain waits for
     * everything still out.  Waiting for each transfer in turn leaves the wire
     * idle between them - about a quarter of a frame, measured - because the
     * next one cannot start until a task has been scheduled to start it.  The
     * buffers stay the hardware's until drain returns.
     */
    int32_t (*uart_dma_submit)(int port, const void *buf, size_t len);
    ag_err_t (*uart_dma_drain)(int port);
    /*
     * ABI 0.56: the bus from the other end of the clock, appended past
     * spi_config so that a driver built before this reads exactly what it did.
     *
     * spi_slave_open brings the bus up as a slave and names the select INPUT
     * the peer drives - that pin is part of the interface, so it is given once
     * here rather than on every transfer.  khz is what the caller expects the
     * peer to run at; a slave has no clock of its own to set it on.
     *
     * spi_slave_xfer is full duplex like spi_xfer: `tx` and `rx` are the same
     * length and `len` is at most AG_PORT_SPI_MAX_XFER (8192).  It blocks until
     * the peer has clocked the block or timeout_ms has passed, and a timeout is
     * -AG_ETIMEDOUT with nothing written to `rx` - bytes nobody clocked are not
     * a frame.  -AG_ENODEV means the bus was not opened as a slave first.
     */
    ag_err_t (*spi_slave_open)(int bus, int cs, uint32_t khz);
    ag_err_t (*spi_slave_xfer)(int bus, const void *tx, void *rx, size_t len,
                               uint32_t timeout_ms);

    /*
     * ABI 0.57: the same bus, kept armed by the kernel, as a byte stream.
     *
     * spi_slave_xfer is one transaction and the caller waits for it.  On a wire
     * where the peer clocks blocks back to back, the time between one transfer
     * completing and the next being queued is time with nobody listening, and a
     * select pulse that falls inside it is lost silently.  The kernel does not
     * have that window: it keeps several blocks armed and refills them as they
     * complete, at a priority it chooses rather than one a driver is given.
     *
     * So a driver that wants the slave's bytes registers four calls instead.
     * spi_link_open(bus, cs, khz, block) brings the bus up as a slave through
     * exactly the path spi_slave_open uses - the pins and the clock from
     * BOARD.CFG, the drive strength from `spi<bus>.drive` - and starts the
     * service.  `block` is the unit of every transaction in both directions and
     * has to be a whole number of words, because the engine writes words; it is
     * at most AG_PORT_SPI_MAX_XFER.  `khz` is what the caller expects the peer
     * to run at - a slave has no clock of its own to set it on.
     *
     * spi_link_write takes what fits of `buf` and returns the count, or
     * -AG_EAGAIN when the transmit ring is full: it never blocks and never
     * drops, so the remainder is the caller's to offer again.  spi_link_read
     * waits up to timeout_ms for bytes the peer clocked and returns how many,
     * or -AG_EAGAIN when nothing arrived.  0 polls; UINT32_MAX waits.
     *
     * spi_link_close stops the service task, waits for it, and gives the bus
     * back, so a driver that closes on unload leaves no task behind.  Both it
     * and a link the driver never closed are torn down when the driver's module
     * is unloaded, the kernel taking back what a module forgot.
     *
     * The bytes are bytes: no framing, no channels, no classes, and a block
     * carries as many of them as a block holds.  What arrived is counted in
     * bytes and nothing more - the layer above owns every boundary.
     */
    ag_err_t (*spi_link_open)(int bus, int cs, uint32_t khz, uint32_t block);
    ag_err_t (*spi_link_close)(int bus);
    int32_t (*spi_link_write)(int bus, const void *buf, size_t len);
    int32_t (*spi_link_read)(int bus, void *buf, size_t len,
                             uint32_t timeout_ms);

    /*
     * The counters, while the link is alive, and this one is not a convenience.
     *
     * The first hardware round in which the slave wedged produced no evidence
     * at all: the close line never printed, because nothing got far enough to
     * unload the driver that would have closed the link.  An instrument that
     * only reports at the end does not report on the failures that matter - the
     * ones that hang the board - so the same numbers are readable at any time.
     *
     * -AG_ENODEV when no link has ever been opened on that bus; a link that was
     * opened and has been closed answers AG_OK with open == false and the
     * counters cleared.  See ag_spilink_stats_t for how to read them.
     */
    ag_err_t (*spi_link_stats)(int bus, ag_spilink_stats_t *out);

    /* ABI 0.59: receive by DMA into the caller's buffer. */
    int32_t (*uart_dma_read)(int port, void *buf, size_t len,
                             uint32_t timeout_ms);
    /*
     * ABI 0.60: an SPI link at either end of the clock, and framed: every
     * transaction is a `frame`-byte frame whose header says how much of it is
     * data and how much room the sender has, so the stream carries no padding
     * and never overruns the far end.  Read, write, close and stats are the
     * spi_link_* calls above.  A master must be framed.  `frame` is this
     * end's largest, a multiple of 64, or 0 for the board's own ([wire]
     * frame in SYSTEM.CFG, 4096 if it says none); the link runs at the
     * smaller of the two ends', which stats report once they have agreed.
     */
    ag_err_t (*spi_link_open2)(int bus, int cs, uint32_t khz, uint32_t frame,
                               uint32_t flags);
    /* ABI 0.60: write all of buf, waiting for room; returns what was taken
     * once timeout_ms passes with nothing more accepted */
    int32_t (*spi_link_write_wait)(int bus, const void *buf, size_t len,
                                   uint32_t timeout_ms);
    /*
     * ABI 0.60, block mode: one block in, sent again if lost only when
     * flags has AG_SPILINK_RELIABLE, of any size up to the link's transmit
     * ring; one block out, in the order sent, or a LOST notice for blocks
     * that were lost and not sent again.  One writer and one reader a link:
     * once a call has begun a block it waits for the rest of it, whatever
     * the timeout, as the stream cannot be cut inside a block.
     */
    int32_t (*spi_link_send)(int bus, const void *buf, size_t len,
                             uint32_t flags, uint32_t timeout_ms);
    int32_t (*spi_link_recv)(int bus, void *buf, size_t cap,
                             ag_spilink_block_t *info, uint32_t timeout_ms);
    /*
     * ABI 0.61: the same framed link over a UART - the same frames, sent
     * again when lost, blocks, sessions, the frame agreed as the smaller of
     * the two boards' (`frame` 0: [wire] frame in SYSTEM.CFG) - carried by
     * DMA (AG_UARTLINK_DMA) or through the port's driver, each frame the
     * length it is, both ends equal.  The port comes up at `baud` with
     * BOARD.CFG's pins.  flags are spi_link_open2's AG_SPILINK_BLOCKS and
     * AG_SPILINK_DROP, and AG_UARTLINK_DMA; the stats are the SPI link's
     * struct, with blocks_clocked frames sent, blocks_data frames received
     * and timeouts the bytes skipped while looking for a frame; stalls the
     * port's receive pieces lost to a reader behind; and each damaged frame
     * told by where the next good one began: short_frames the ones bytes
     * fell out of (wire_us those bytes), blocks_unarmed the ones the right
     * length and wrong - bits the line turned.
     */
    ag_err_t (*uart_link_open)(int port, uint32_t baud, uint32_t frame,
                               uint32_t flags);
    ag_err_t (*uart_link_close)(int port);
    ag_err_t (*uart_link_stats)(int port, ag_spilink_stats_t *out);
    int32_t (*uart_link_write)(int port, const void *buf, size_t len);
    int32_t (*uart_link_write_wait)(int port, const void *buf, size_t len,
                                    uint32_t timeout_ms);
    int32_t (*uart_link_read)(int port, void *buf, size_t len,
                              uint32_t timeout_ms);
    int32_t (*uart_link_send)(int port, const void *buf, size_t len,
                              uint32_t flags, uint32_t timeout_ms);
    int32_t (*uart_link_recv)(int port, void *buf, size_t cap,
                              ag_spilink_block_t *info, uint32_t timeout_ms);
    /*
     * ABI 0.62: a block in two parts - a head the driver puts on, and the
     * caller's bytes - one block on the wire, so a driver needs no buffer of
     * its own to join or split them.  recv2 fills head first and returns the
     * bytes placed in both; what does not fit is dropped.
     */
    int32_t (*spi_link_send2)(int bus, const void *head, size_t hlen,
                              const void *buf, size_t len, uint32_t flags,
                              uint32_t timeout_ms);
    int32_t (*spi_link_recv2)(int bus, void *head, size_t hcap, void *buf,
                              size_t cap, ag_spilink_block_t *info,
                              uint32_t timeout_ms);
    int32_t (*uart_link_send2)(int port, const void *head, size_t hlen,
                               const void *buf, size_t len, uint32_t flags,
                               uint32_t timeout_ms);
    int32_t (*uart_link_recv2)(int port, void *head, size_t hcap, void *buf,
                               size_t cap, ag_spilink_block_t *info,
                               uint32_t timeout_ms);
    /*
     * ABI 0.73: spi_xfer's write, queued and not waited for.  `tx` is the
     * caller's own memory - DMA-capable and word-aligned, or -AG_EINVAL - and
     * it is the wire's until spi_write_wait returns: write into it before then
     * and the panel gets whatever is there when the engine reaches it.  Two
     * can be out at once; a third waits for the oldest.  Anything else on the
     * bus, and any gpio_write, waits for them first, so a driver that shares
     * its bus needs no care beyond the buffer - but a driver that toggles a
     * pin between writes (a panel's D/C line) waits at every toggle, and
     * should skip the toggles that change nothing.
     */
    ag_err_t (*spi_write_start)(int bus, int cs, const void *tx, size_t len) AG_SINCE_73;
    ag_err_t (*spi_write_wait)(int bus) AG_SINCE_73;

    /*
     * ABI 0.78: n steps to one chip, each written and read under a repeated
     * START right after the one before - as many in one transaction as the
     * controller's command list holds (three of one byte out and one in on
     * the ESP32, one on the S3), and the bus held between transactions.  For
     * a chip whose state runs out between transfers: a 6-button Mega Drive
     * pad behind a PCF8574 counts SELECT's edges and forgets the count after
     * ~400 us without one (the CYD's, at 3.3 V), and a transfer each with the
     * program's own time between them lost it in a third of the reads while
     * a game drew.  A step's write lands at its last byte's ACK, so several
     * bytes in one step are several edges ~22 us apart at 400 kHz.
     */
    ag_err_t (*i2c_steps)(int bus, uint8_t addr, const ag_i2c_step_t *steps,
                          size_t n, uint32_t timeout_ms) AG_SINCE_78;
} ag_io_api_t;

/* ------------------------------------------------------------------------ */
/* time                                                                     */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint16_t year;
    uint8_t  month;  /* 1..12 */
    uint8_t  day;    /* 1..31 */
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
    uint8_t  weekday; /* 0 = Sunday */
} ag_datetime_t;

typedef struct ag_time_api {
    uint32_t size;

    ag_time_t (*us)(void);  /* microseconds since boot                     */
    uint32_t (*ms)(void);   /* milliseconds since boot                     */
    uint64_t (*cycles)(void); /* CPU cycles of the calling core, 32-bit wrap  */

    void (*delay_ms)(uint32_t ms);
    void (*delay_us)(uint32_t us); /* busy-wait below ~1 ms                */

    ag_err_t (*get_datetime)(ag_datetime_t *out);
    ag_err_t (*set_datetime)(const ag_datetime_t *dt);

    /* Periodic callback on a kernel timer task; returns a handle. */
    ag_handle_t (*timer_create)(uint32_t period_us, bool periodic,
                                void (*fn)(void *), void *arg);
    ag_err_t (*timer_delete)(ag_handle_t h);
} ag_time_api_t;

/* ------------------------------------------------------------------------ */
/* task - threads and synchronisation inside a process                      */
/* ------------------------------------------------------------------------ */

typedef void *ag_thread_t;
typedef void *ag_svc_t; /* a service task owned by a module (ABI 0.50) */
typedef void *ag_mutex_t;
typedef void *ag_sem_t;
typedef void *ag_queue_t;

enum ag_thread_flags {
    AG_THREAD_APP_CORE = 0,      /* run on the application core (default)   */
    AG_THREAD_SYS_CORE = 1u << 0,/* run on the system core                  */
    AG_THREAD_ANY_CORE = 1u << 1,
};

typedef struct ag_task_api {
    uint32_t size;

    ag_thread_t (*create)(void (*fn)(void *), void *arg, const char *name,
                          size_t stack, int priority, uint32_t flags);
    void (*exit)(void);
    ag_err_t (*join)(ag_thread_t t, uint32_t timeout_ms);
    void (*yield)(void);
    void (*sleep_ms)(uint32_t ms);
    ag_thread_t (*self)(void);

    ag_mutex_t (*mutex_create)(void);
    void (*mutex_delete)(ag_mutex_t m);
    bool (*mutex_lock)(ag_mutex_t m, uint32_t timeout_ms);
    void (*mutex_unlock)(ag_mutex_t m);

    ag_sem_t (*sem_create)(uint32_t initial, uint32_t max);
    void (*sem_delete)(ag_sem_t s);
    bool (*sem_take)(ag_sem_t s, uint32_t timeout_ms);
    void (*sem_give)(ag_sem_t s);

    ag_queue_t (*queue_create)(uint32_t items, size_t item_size);
    void (*queue_delete)(ag_queue_t q);
    bool (*queue_send)(ag_queue_t q, const void *item, uint32_t timeout_ms);
    bool (*queue_recv)(ag_queue_t q, void *item, uint32_t timeout_ms);

    /* Disable preemption on the current core; keep it short. */
    void (*critical_enter)(void);
    void (*critical_exit)(void);

    /*
     * ABI 0.51: bytes of stack the current task has never touched.
     *
     * For code that runs on a stack it does not own.  A driver called from a
     * display callback, a filesystem hook or an input poll is spending the
     * caller's, and the caller declared its size for its own work rather than
     * for whatever a driver might do next.  PHONE.SYS on a board with no
     * framebuffer sends the picture from inside blit_rect - the band encoder,
     * the WebSocket framing and all of lwIP - and eight kilobytes, which is
     * what an application gets by default, is not enough for that: three board
     * resets in seventeen runs, every one a stack overflow in the drawing
     * application.
     *
     * A watermark, not a live figure: it is the low tide of this task since it
     * started, so it is conservative in the right direction.  Zero if the port
     * cannot tell.
     */
    uint32_t (*stack_left)(void);

    /*
     * A TASK A LOADABLE DRIVER MAY OWN (ABI 0.50).
     *
     * create() above refuses a caller with no current process, and the reason
     * is sound - a thread must belong to something that can be made to end, and
     * a driver was not that.  So a .SYS polled from whatever callback the
     * kernel happened to make: right for a panel that is asked to blit, wrong
     * for anything whose job is to WATCH.  REMDISP says so in its own source; a
     * node link cannot work at all that way, because ten polls a second is a
     * ceiling of sixty kilobytes and a node has to hear what it did not ask
     * for.
     *
     * A service task belongs to the MODULE, which is the owner create() could
     * not point at.  ONLY VALID FROM ag_driver_init, the same rule dev->add
     * follows: outside it there is nothing to own the task, and an unowned task
     * is one nothing can ever stop.
     *
     * NO PRIORITY ARGUMENT, deliberately.  Applications run at three levels and
     * a service task runs below all of them.  A driver task above applications
     * has cost this project a game - the wire's own task sat there, never
     * blocked, and 40 fps became unplayable until it was moved down - so the
     * choice is not offered.  `flags` is reserved and must be 0.
     *
     * THE STOP PROTOCOL IS COOPERATIVE, and it must be: the task runs code
     * inside the module's image, so the image cannot be freed under it.  Check
     * svc_stopping() in the loop and return when it is true.  A task that never
     * returns is not killed - killing it would leave whatever it holds held for
     * ever - it is complained about, and its module stays mapped.  That is a
     * leak, and it is enormously better than executing memory that has been
     * given back.
     */
    ag_svc_t (*svc_start)(void (*fn)(void *), void *arg, const char *name,
                          size_t stack, uint32_t flags);
    bool (*svc_stopping)(ag_svc_t s);
} ag_task_api_t;

/* ------------------------------------------------------------------------ */
/* proc - processes                                                         */
/* ------------------------------------------------------------------------ */

typedef enum {
    AG_PS_LOADING = 0,
    AG_PS_RUNNING,
    AG_PS_BACKGROUND,
    AG_PS_STOPPED,
    AG_PS_ZOMBIE,
} ag_proc_state_t;

typedef struct {
    ag_pid_t        pid;
    char            name[32];
    ag_proc_state_t state;
    bool            foreground;
    size_t          mem_used;
    uint32_t        cpu_permille; /* rough CPU share, 0..1000              */
    ag_time_t       started;
    /* 0=low, 1=normal, 2=high — see ag_proc_prio_t in argon/proc.h */
    uint8_t         priority;
} ag_procinfo_t;

enum ag_spawn_flags {
    AG_SPAWN_FOREGROUND = 0,
    AG_SPAWN_BACKGROUND = 1u << 0,
    AG_SPAWN_RESIDENT = 1u << 1, /* TSR: stays loaded after ag_main returns */
    AG_SPAWN_NO_CONSOLE = 1u << 2,
    /* Caller will ag_session_bind_to(); do not auto-bind (avoids wiping parked builtins). */
    AG_SPAWN_NO_SESSION = 1u << 3,
    /*
     * Run on the system core instead of the application core.
     *
     * The default is the application core, which is what keeps a busy
     * application off the core the console and the shells run on.  That was
     * not always so: the core used to be chosen by AG_SPAWN_BACKGROUND, which
     * the shell's `run` sets for a different reason entirely - so that it is
     * not blocked while the image loads - and so every application ever
     * started from a prompt ran on the system core.  A program that never
     * yielded then took every shell with it and the board had to be reset.
     *
     * Ask for this only for work that belongs beside the system: it buys
     * nothing and costs the console its core.
     */
    AG_SPAWN_SYSTEM_CORE = 1u << 4,
};

typedef struct ag_proc_api {
    uint32_t size;

    /* Load and run; returns the child's exit code (blocking). */
    int32_t (*exec)(const char *path, int argc, const char **argv);
    /* Load and run asynchronously; returns pid. */
    ag_pid_t (*spawn)(const char *path, int argc, const char **argv,
                      uint32_t flags);
    ag_err_t (*wait)(ag_pid_t pid, int32_t *exit_code, uint32_t timeout_ms);
    ag_err_t (*kill)(ag_pid_t pid);
    ag_pid_t (*self)(void);
    ag_err_t (*enumerate)(uint32_t index, ag_procinfo_t *out);
    ag_err_t (*foreground)(ag_pid_t pid);

    const char *(*getenv)(const char *key);
    ag_err_t (*setenv)(const char *key, const char *value);

    /*
     * True once, when the system has asked this process to stop - Ctrl+C, or
     * another process being polite about it.  Reading it clears it.
     *
     * An application that checks this between pieces of work is one that can be
     * asked to stop and tidy up after itself.  One that does not is one that has
     * to be killed, which works but throws away whatever it was in the middle
     * of.  Long loops should check it; short programs need not bother.
     */
    bool (*interrupted)(void);

    /*
     * Arms a deadline for this process: if it does not call sys->heartbeat()
     * within `ms`, the supervisor treats it as hung and stops it.  0 disarms.
     *
     * Opt-in, and deliberately so.  A deadline the system imposed would be wrong
     * for every application that legitimately waits a long time - for a key, for
     * a card, for a reply - and being killed for waiting is worse than not being
     * watched.  An application that arms this is saying it knows how long its own
     * work takes, which is a promise only it can make.
     */
    void (*watchdog)(uint32_t ms);

    /*
     * ABI 0.20: true while this process's session slot has keyboard/display
     * focus.  Outside focus, apps should not flush/swap or run heavy redraw.
     */
    bool (*focused)(void);

    /* ------------------------------------------------------------------ */
    /* ABI 0.53: moving to another board, by consent                      */
    /* ------------------------------------------------------------------ */
    /*
     * Three calls, and between them they are the whole of migration level 1.
     * There is no callback and no hook: the program decides WHEN it is at a
     * safe point, which is the one thing only it can know.  See
     * AG_AXE_CAN_MIGRATE for the promise these implement.
     *
     * The shape, whole:
     *
     *     int ag_main(int argc, char **argv)
     *     {
     *         state_t s = {0};
     *         (void)ag_migrate_restore(&s, sizeof s);   // 0 = a fresh start
     *         reopen_whatever_this_needs();             // OURS to do
     *         for (;;) {
     *             work(&s);
     *             if (ag_interrupted()) {
     *                 if (ag_migrate_wanted()) ag_migrate_save(&s, sizeof s);
     *                 return 0;
     *             }
     *         }
     *     }
     *
     * WHAT IS NOT MOVED, and it is most things: the arena, open handles, the
     * screen, threads.  Only the bytes handed to save() travel.  That is a
     * deliberate floor rather than a first draft - four megabytes of arena at
     * five megabytes a second is eight tenths of a second of a frozen program,
     * so a level that moved everything would be a level nobody would use.
     */

    /* True while the interruption that is being reported is a request to move
     * rather than a request to stop.  Meaningless unless interrupted(). */
    bool (*migrate_wanted)(void);

    /*
     * Hand over the state to carry across.  At most AG_MIGRATE_MAX bytes, once
     * per request; -AG_ERANGE above that, -AG_EPERM when nobody asked.
     *
     * Small on purpose.  A program that needs megabytes moved is a program
     * whose data should have been on a disc both boards can reach.
     */
    ag_err_t (*migrate_save)(const void *state, uint32_t len);

    /*
     * The state this copy was started with, or 0 if it was started fresh.
     * Returns the bytes written, -AG_ERANGE if `cap` is too small to hold what
     * was saved - which is a version mismatch between two builds of the same
     * program, and worth failing loudly rather than truncating.
     */
    int32_t (*migrate_restore)(void *out, uint32_t cap);

    /*
     * ABI 0.79: a command line for this process's slot to run once it has
     * ended, as if typed at the slot's prompt - "run c:\md.axe", then the
     * caller itself again.  Up to AG_THEN_MAX of them wait, in order, each at
     * most AG_THEN_LINE bytes; -AG_ENOSPC past that, -AG_ENOENT for a process
     * that has no slot.  For a program that starts another and need not be in
     * memory while it runs: the file manager on a board without PSRAM, whose
     * 44 KB left the Mega Drive short of its video memory.
     *
     * %errorlevel% in the line is what the program before it returned, or why
     * it did not start (31 Dec 2026; a kernel before that leaves it as it is).
     */
    ag_err_t (*then)(const char *cmdline) AG_SINCE_79;

    /*
     * ABI 0.85: this process works the edges of the glass itself - a game with
     * its buttons there, a keyboard.  A quick pull up from the bottom edge then
     * stays with it, and leads home only when the finger has first rested at
     * the edge for half a second.
     */
    void (*keep_edges)(bool keep) AG_SINCE_85;
} ag_proc_api_t;

#define AG_THEN_MAX  2u
#define AG_THEN_LINE 192u

/* The most that travels with a migrating program.  See migrate_save. */
#define AG_MIGRATE_MAX 1024u

/* ------------------------------------------------------------------------ */
/* cfg - system / board configuration access                                */
/* ------------------------------------------------------------------------ */

typedef struct ag_cfg_api {
    uint32_t size;

    /* Keys use "section.item" notation, e.g. "display.rotation". */
    ag_err_t (*get_str)(const char *key, char *buf, size_t len);
    int32_t (*get_int)(const char *key, int32_t def);
    bool (*get_bool)(const char *key, bool def);
    ag_err_t (*set_str)(const char *key, const char *value);
    ag_err_t (*commit)(void);

    /*
     * ABI 0.71: this application's OWN settings, in `C:\CFG\<APP>.CFG`.
     *
     * The system's file above is the board's - a network, a driver, a screen -
     * and an application has no business writing it.  What an application does
     * have is a handful of things it must remember between runs: where the shop
     * keeps programs, which session it was paired with, whether the user likes
     * green.  That lives in a file of its own, named from the application's own
     * name in its image header, so the name is not an argument and one program
     * cannot reach another's settings by asking for them.
     *
     * The format is SYSTEM.CFG's: `key = value`, `;` for comments.  A person may
     * open it, and the shop's answer to "where do my programs go" is one line in
     * it.  app_path() is there so a program can tell the user where to look.
     *
     * Nothing here is required to be fast - a settings read is a small file read
     * and a write is a whole-file rewrite through a temporary - because the
     * calls are rare by nature.
     */
    ag_err_t (*app_get)(const char *key, char *buf, size_t len) AG_SINCE_71;
    int32_t (*app_get_int)(const char *key, int32_t def) AG_SINCE_71;
    ag_err_t (*app_set)(const char *key, const char *value) AG_SINCE_71;
    ag_err_t (*app_path)(char *buf, size_t len) AG_SINCE_71;
} ag_cfg_api_t;

/* ------------------------------------------------------------------------ */
/* radio vocabulary - shared by the net provider class and the wifi API      */
/* ------------------------------------------------------------------------ */
/*
 * These sit above both users because both need them: ag_net_ops_t below
 * carries the station half of an external radio, and ag_wifi_api_t further
 * down is the same vocabulary as an application sees it.  They were declared
 * with the wifi API until ABI 0.48 gave a provider on a wire a station to
 * drive; nothing about them changed in the move.
 */

#define AG_WIFI_SSID_MAX 32 /* an SSID is at most 32 bytes, not NUL-counted   */
#define AG_WIFI_PASS_MAX 63 /* a WPA key is 8..63 characters                  */

/* Security of a network, ag_wifi_ap_t.auth.  Ordered as the port orders it. */
enum {
    AG_WIFI_SEC_OPEN = 0,
    AG_WIFI_SEC_WEP,
    AG_WIFI_SEC_WPA,
    AG_WIFI_SEC_WPA2,
    AG_WIFI_SEC_WPA3,
    AG_WIFI_SEC_ENTERPRISE,
    AG_WIFI_SEC_OTHER,
};

/* Station link state, ag_wifi_status_t.state. */
enum {
    AG_WIFI_ST_OFF = 0,   /* radio not started                               */
    AG_WIFI_ST_IDLE,      /* on, joined to nothing                           */
    AG_WIFI_ST_JOINING,   /* association or DHCP in progress                 */
    AG_WIFI_ST_JOINED,    /* associated; an address may still be coming      */
};

/* One network a scan found. */
typedef struct {
    char    ssid[AG_WIFI_SSID_MAX + 1];
    uint8_t bssid[6];
    int8_t  rssi;    /* dBm, negative                                        */
    uint8_t channel;
    uint8_t auth;    /* AG_WIFI_SEC_*                                         */
} ag_wifi_ap_t;

/* Where the station half stands.  The key is never reported. */
typedef struct {
    uint8_t  state;      /* AG_WIFI_ST_*                                     */
    char     ssid[AG_WIFI_SSID_MAX + 1]; /* joined or being joined          */
    uint8_t  bssid[6];   /* the access point actually joined, or zeros       */
    bool     pinned;     /* this access point was asked for by name          */
    int8_t   rssi;
    uint8_t  channel;
    uint32_t attempts;   /* association attempts since the last join         */
    int32_t  last_reason;/* the port's own disconnect reason code            */
} ag_wifi_status_t;

/* ------------------------------------------------------------------------ */
/* net - TCP sockets (OpenEth in QEMU today; Wi-Fi later on hardware)       */
/* ------------------------------------------------------------------------ */

/*
 * Handles are opaque and distinct from filesystem handles.  Close them with
 * net->close, not fs->close.  IPv4 addresses and ports are host byte order.
 * timeout_ms of UINT32_MAX means "wait forever"; 0 means "return at once"
 * (typically -AG_EAGAIN when nothing is ready).
 */
typedef struct ag_net_api {
    uint32_t size;

    bool (*ready)(void);
    ag_err_t (*wait_ready)(uint32_t timeout_ms);
    ag_err_t (*ifaddr)(uint32_t *addr_out); /* host-order IPv4 */

    ag_handle_t (*tcp_listen)(uint16_t port);
    ag_handle_t (*tcp_accept)(ag_handle_t listen, uint32_t timeout_ms);
    ag_handle_t (*tcp_connect)(uint32_t addr, uint16_t port,
                               uint32_t timeout_ms);

    int32_t (*send)(ag_handle_t sock, const void *buf, size_t len);
    int32_t (*recv)(ag_handle_t sock, void *buf, size_t len);
    ag_err_t (*close)(ag_handle_t sock);

    /* ABI 0.13: O_NONBLOCK.  send/recv then return -AG_EAGAIN instead of stalling. */
    ag_err_t (*set_nonblock)(ag_handle_t sock, bool on);

    /*
     * ABI 0.33: a name into a host-order IPv4 address.  A dotted quad is
     * answered without asking anything, so this is also the way to read one.
     *
     * Blocks for as long as the resolver takes - seconds, when a server is
     * slow - and there is no timeout to pass, because the stack that owns the
     * resolver does not offer one.  -AG_ENOENT for a name that does not
     * resolve, -AG_EAGAIN before the interface has an address of its own.
     */
    ag_err_t (*resolve)(const char *host, uint32_t *addr_out);

    /*
     * ABI 0.50: throw this connection away instead of closing it.
     *
     * `close` is a promise to deliver what is already queued, and TCP keeps
     * that promise for as long as it takes - which against a peer that has
     * stopped reading is for ever.  Measured on the CYD: a client killed with
     * its socket open left 11520 bytes queued on our side and 32 KB of heap
     * held, and nothing but taking the interface down returned it.
     *
     * This sends a reset: the far end is told, the queue is discarded, the
     * memory comes back now.  Use it only for a peer already judged gone - a
     * send that has stalled past its deadline, a client that has proved
     * nothing for half a minute.  Everything else should close.
     */
    ag_err_t (*reset)(ag_handle_t sock);

    /*
     * ABI 0.69: one HTTP(S) exchange through the kernel's own client.
     *
     * The body goes to `dest` (an already resolved absolute path) and `status`
     * gets the last status code; `dest` NULL discards the body and `status`
     * NULL discards the code.  `method` is "GET" or "POST"; `headers` is extra
     * "Name: value\r\n" lines or NULL; `body`/`body_len` are the request body
     * for a POST.
     *
     * No console output at all - this is the path an application polls with.
     * -AG_ENOTSUP for https in a build without TLS; -AG_ENOENT/-AG_EACCES for
     * 404-410/401-403, so a caller can tell "no such file" from "the server is
     * broken"; -AG_ETIMEDOUT when the server accepted and then said nothing.
     */
    ag_err_t (*http_request)(const char *method, const char *url,
                             const char *headers, const void *body,
                             uint32_t body_len, const char *dest,
                             uint16_t *status) AG_SINCE_71;

    /*
     * ABI 0.74: a TLS client socket.  Connect to host:port, verify the peer
     * against the built-in root bundle, and hand back an ordinary handle that
     * send/recv/close/set_nonblock/reset work on exactly as a plain socket -
     * so an application reaches a server over TLS without learning a second
     * API.  By host NAME (the certificate is checked against it), not an
     * address.  Non-blocking from the start.  -AG_ENOSYS in a build without
     * TLS; a negative handle (an -AG_E* code) on any failure - name, connect,
     * or a certificate that does not check out.
     */
    ag_handle_t (*tls_connect)(const char *host, uint16_t port,
                               uint32_t timeout_ms) AG_SINCE_76;
} ag_net_api_t;

/*
 * Class vtable for an AG_DEV_NET device (ABI 0.43), read by the kernel's socket
 * layer when `net use <dev>` binds this device as the active network provider.
 * A .SYS talking to an external radio coprocessor publishes it as class_ops in
 * ag_dev_add; it is not reached through dev->open/ops() by an application.
 *
 * It mirrors, function for function, what the built-in stack does - the same
 * shape as components/argon_port/include/argon/port/net.h, because the kernel
 * clients above it (net.c, netio.c, httpc.c, ftpc.c, ssh.c, ...) are written
 * against exactly that shape and must not be able to tell which provider is
 * underneath.  `dev` is the device the kernel bound; recover the driver's state
 * with dev->get_priv(dev).
 *
 * SOCKET IDS.  listen/accept/connect hand back the coprocessor's own small
 * integers; the kernel wraps them into ag_handle_t exactly as it wraps a port
 * fd.  A negative return is an -AG_E* code.  Because only one provider is active
 * at a time the id space belongs to whoever is bound, so no tagging is needed.
 *
 * THE recv_now / wait_readable SPLIT is the contract that matters: recv_now must
 * return whatever has already arrived and never block (-AG_EAGAIN when nothing
 * has), and wait_readable must answer within its timeout without a blocking
 * read underneath.  A driver over a wire keeps a per-socket receive buffer fed
 * by the coprocessor's unsolicited pushes and answers both out of it; recv()
 * (which the ABI allows to block) may loop over the same buffer.
 */
typedef struct ag_net_ops {
    uint32_t size;

    ag_err_t (*start)(ag_device_t *dev);
    bool (*ready)(ag_device_t *dev);
    ag_err_t (*ifaddr)(ag_device_t *dev, uint32_t *addr_out); /* host-order */
    ag_err_t (*resolve)(ag_device_t *dev, const char *host, uint32_t *addr_out);

    int (*listen)(ag_device_t *dev, uint16_t port);
    int (*accept)(ag_device_t *dev, int listen_fd, uint32_t timeout_ms);
    int (*connect)(ag_device_t *dev, uint32_t addr, uint16_t port,
                   uint32_t timeout_ms);

    int32_t (*send)(ag_device_t *dev, int fd, const void *buf, size_t len);
    int32_t (*recv)(ag_device_t *dev, int fd, void *buf, size_t len);
    void (*net_close)(ag_device_t *dev, int fd);
    ag_err_t (*nonblock)(ag_device_t *dev, int fd, bool on);

    int (*wait_readable)(ag_device_t *dev, int fd, uint32_t timeout_ms);
    int32_t (*recv_now)(ag_device_t *dev, int fd, void *buf, size_t len);

    /*
     * THE STATION HALF (ABI 0.48).  All six are NULL on a provider that is not
     * a Wi-Fi radio - a GSM modem has sockets and no networks to list - so the
     * kernel probes with AG_HAS before every call and reports no radio when
     * they are absent.  A provider that fills them fills all six.
     *
     * Sockets alone do not make a remote radio indistinguishable from a local
     * one.  `wifi scan` and `wifi connect` are how a person points at the air,
     * and a board whose only radio is at the far end of a wire has to answer
     * both, or the operator has to know which board is which - which is the
     * whole thing this exists to avoid.
     *
     * The semantics are ag_wifi_api_t's, exactly, because that is what the
     * kernel's own radio does and neither the shell nor an application may be
     * able to tell which one answered: scan blocks a second or two and reports
     * in `found` how many networks were SEEN, which may exceed the `max` it had
     * room to return; connect returns when the attempt has been MADE, not when
     * it has succeeded, and the caller polls status().
     */
    ag_err_t (*wifi_start)(ag_device_t *dev);
    ag_err_t (*wifi_stop)(ag_device_t *dev);
    ag_err_t (*wifi_scan)(ag_device_t *dev, ag_wifi_ap_t *out, uint32_t max,
                          uint32_t *found);
    ag_err_t (*wifi_connect)(ag_device_t *dev, const char *ssid,
                             const char *pass, const uint8_t bssid[6]);
    ag_err_t (*wifi_disconnect)(ag_device_t *dev);
    ag_err_t (*wifi_status)(ag_device_t *dev, ag_wifi_status_t *out);
} ag_net_ops_t;

/* ------------------------------------------------------------------------ */
/* audio - PCM output (built-in pcmnull discard; I2S/virt via .SYS)         */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint32_t rate;     /* Hz, typically 22050 */
    uint8_t  channels; /* 1 or 2 */
    uint8_t  bits;     /* 16 */
} ag_audio_fmt_t;

/* Cumulative stream accounting for virtual/HW PCM sinks (GETSTATS). */
typedef struct {
    uint64_t bytes_in;           /* accepted from write() */
    uint64_t bytes_sent;         /* delivered to host/HW */
    uint64_t bytes_drop_noclient;/* no peer / not open */
    uint64_t bytes_drop_overflow;/* ring/TCP backpressure */
    uint32_t eagain_events;      /* send returned EAGAIN */
    uint32_t overflow_events;    /* ring overflow discards */
    uint32_t ring_used;          /* bytes pending in driver ring */
    uint32_t ring_cap;           /* ring capacity */
} ag_audio_stats_t;

typedef struct ag_audio_api {
    uint32_t size;

    /* Always 1 after devices init (built-in /dev/pcmnull). */
    int (*present)(void);
    /* 1 only when a real hardware backend is open (never for pcmnull). */
    int (*is_hw)(void);

    /* Exclusive open of the built-in null sink; fmt NULL → board rate stereo s16. */
    ag_err_t (*open)(const ag_audio_fmt_t *fmt);
    void (*close)(void);

    /*
     * Interleaved signed PCM.  `frames` is sample-frames (stereo L+R = 1).
     * Returns frames accepted, or a negative -AG_Exxx.  May drop on overrun
     * rather than block the emulator for long.
     */
    int32_t (*write)(const int16_t *pcm, int32_t frames);
    /* Best-effort free space in frames. */
    int32_t (*space)(void);
} ag_audio_api_t;

/* ------------------------------------------------------------------------ */
/* ble - Bluetooth Low Energy for applications (ABI 0.34)                   */
/* ------------------------------------------------------------------------ */

/*
 * BLE-MIDI was the first radio an application got (0.34), because a MIDI
 * controller was the first application that wanted one.  0.38 gives it the rest,
 * the same general central and peripheral the shell has driven and the board has
 * proven end to end: observe what is in range, connect to a device and read or
 * write any characteristic, or be a device a phone reads and writes.  The port
 * carries all of it (argon/port/ble.h); this is the appended, feature-probed
 * surface of it - entries are NULL where the build left a role out.
 */

/* How much text a name, a UUID, or one characteristic value can be. */
#define AG_BLE_NAME_MAX  31
#define AG_BLE_UUIDS_MAX 6  /* 16-bit service UUIDs kept per advertised device */
#define AG_BLE_UUID_STR  37 /* a UUID as text, 128-bit form + terminator       */
#define AG_BLE_VAL_MAX   256 /* most of one characteristic value, bytes         */

/* Characteristic properties, the bits GATT advertises about what you may do. */
#define AG_BLE_PROP_READ   0x02
#define AG_BLE_PROP_WNORSP 0x04 /* write without a response                    */
#define AG_BLE_PROP_WRITE  0x08
#define AG_BLE_PROP_NOTIFY 0x10
#define AG_BLE_PROP_INDIC  0x20

/* One discovered service: a range of handles and what it is. */
typedef struct {
    char     uuid[AG_BLE_UUID_STR];
    uint16_t start; /* first handle of the service                             */
    uint16_t end;   /* last handle of the service                              */
} ag_ble_svc_t;

/* One discovered characteristic.  `handle` is the value handle - the one
 * read()/write() take, not the declaration. */
typedef struct {
    char     uuid[AG_BLE_UUID_STR];
    uint16_t handle;
    uint8_t  props; /* AG_BLE_PROP_* bitmask                                   */
} ag_ble_chr_t;

/*
 * One device the observer saw, as much of it as the advertisement carried.  A
 * field is zero when the advertisement did not have it: no name is an empty
 * string, no appearance is 0, no manufacturer is company 0xffff.  addr_type is
 * the port's own numbering; pass it back to connect() unchanged.
 */
typedef struct {
    uint8_t  addr[6];
    int      addr_type;
    int8_t   rssi;
    bool     connectable;
    char     name[AG_BLE_NAME_MAX + 1];
    uint16_t appearance;
    uint8_t  flags;
    uint8_t  n_uuids;
    uint16_t uuids[AG_BLE_UUIDS_MAX];
    uint16_t company;
} ag_ble_dev_t;

/* The peripheral's standing, from adv_status(). */
typedef struct {
    bool     advertising;
    bool     connected; /* a client is connected right now                     */
    uint32_t writes;    /* how many writes have arrived since adv_start        */
    uint32_t read_len;  /* length of the value clients read                    */
} ag_ble_adv_status_t;

typedef struct ag_ble_api {
    uint32_t size;

    /*
     * Advertise as a BLE-MIDI device under `name` (kept short - it shares a
     * 31-byte advertisement with a 128-bit service UUID).  The radio is started
     * if it was not.  Idempotent; call again to change the name.
     */
    ag_err_t (*midi_advertise)(const char *name);

    /*
     * One MIDI channel-voice message: `status` (0x90|channel for note-on,
     * 0x80|channel for note-off), then two data bytes (note, velocity).  A
     * note-on with velocity 0 is the customary note-off.  -AG_ENODEV until a
     * client has connected and subscribed - there is nowhere to send until
     * then, and midi_ready() says when that is.
     */
    ag_err_t (*midi_send)(uint8_t status, uint8_t data1, uint8_t data2);

    /* True once a client is connected and listening for notes. */
    bool (*midi_ready)(void);

    /* Stop advertising and drop any client. */
    ag_err_t (*adv_stop)(void);

    /*
     * ABI 0.38 - the peripheral, past MIDI: the board as a plain device a phone
     * or PC connects to.  NULL unless the build has CONFIG_ARGON_BLE_PERIPHERAL.
     * One custom service: a value clients read (adv_set_read sets it) and one
     * they write (adv_last_write returns the most recent).  adv_start advertises
     * connectably and forever - a client that leaves does not stop it - and
     * starts the radio if it was off.
     */
    ag_err_t (*adv_start)(const char *name);
    void     (*adv_set_read)(const void *data, uint32_t len);
    int32_t  (*adv_last_write)(uint8_t *out, uint32_t max);
    ag_err_t (*adv_status)(ag_ble_adv_status_t *out);

    /*
     * ABI 0.38 - the central: observe, then connect and talk.  NULL unless the
     * build has CONFIG_ARGON_BLE_CENTRAL.  There is one radio, so one of these
     * at a time: scan is -AG_EBUSY while connected, connect is -AG_EBUSY while
     * scanning, and both are -AG_ENODEV with the radio off (scan/connect start
     * it).  scan blocks for `seconds` (0 = a sensible default) - a scan is a
     * listening window with nothing to return until it closes.
     *
     * connect blocks until the link is up or the attempt failed.  discover walks
     * every service and characteristic into the tables services()/chars() read;
     * it blocks a second or two on a device with many attributes.  read returns
     * the bytes placed in `out` (truncated at the ATT MTU), write with
     * with_response waits for the peer's acknowledgement - without, it returns
     * once queued and a failure is silent, which is what "without a response"
     * means.  A peer that drops the link is not hidden: connected() goes false
     * and the next read/write is -AG_ENODEV.  Nothing here reconnects - the
     * session is the application's to own.
     */
    ag_err_t (*scan)(ag_ble_dev_t *out, uint32_t max, uint32_t *found,
                     uint32_t seconds);
    ag_err_t (*connect)(const uint8_t addr[6], int addr_type,
                        uint32_t timeout_ms);
    ag_err_t (*disconnect)(void);
    bool     (*connected)(void);
    ag_err_t (*discover)(uint32_t timeout_ms);
    uint32_t (*services)(ag_ble_svc_t *out, uint32_t max);
    uint32_t (*chars)(ag_ble_chr_t *out, uint32_t max);
    int32_t  (*read)(uint16_t handle, uint8_t *out, uint32_t max,
                     uint32_t timeout_ms);
    ag_err_t (*write)(uint16_t handle, const void *data, uint32_t len,
                      bool with_response, uint32_t timeout_ms);

    /*
     * ABI 0.40 - raw advertising injection (NULL without the peripheral build).
     * addr is a six-byte address to spoof (forced to static-random), or NULL to
     * keep the board's own; data/len is one legacy advertisement (<= 31 bytes),
     * broadcast non-connectably.  Call it in a loop with a fresh address and
     * payload to put a crowd of fake devices in the air.  The peripheral's
     * adv_start and this share one advertising instance - use one at a time.
     */
    ag_err_t (*adv_raw)(const uint8_t addr[6], const void *data, uint32_t len);

    /*
     * ABI 0.52 - the peripheral pushes bytes to the connected client as a GATT
     * notification on its read characteristic (NULL without the peripheral
     * build).  This is the board->phone direction for a link over BLE: a client
     * cannot be made to poll fast enough for a live screen.  One packet, at most
     * an ATT MTU's worth (~180 bytes after overhead); the caller chunks more.
     * -AG_ENODEV until a client is connected.
     */
    ag_err_t (*adv_notify)(const void *data, uint32_t len);

    /*
     * ABI 0.64 - what a link over BLE needs besides the push.
     *
     * adv_recv takes the oldest write a client made and returns its length (0
     * when none is waiting).  adv_last_write keeps only the newest, and a key's
     * down and up arrive milliseconds apart - a reader that polls slower than
     * that sees only the up.  NULL without the peripheral build.
     *
     * adv_mtu is how many bytes one adv_notify can carry to the client there
     * now, 0 when nobody is connected and subscribed; adv_notify answers
     * -AG_EAGAIN when the radio has no buffer yet, which is "not now", and
     * -AG_ERANGE past adv_mtu.  NULL without the peripheral build.
     *
     * radio_on says whether the system has the radio up.  A driver that serves
     * over BLE asks it rather than calling adv_start, which raises the radio:
     * the radio is the system's to raise (`bt on`, `[bt] on`), as Wi-Fi is.
     */
    int32_t  (*adv_recv)(uint8_t *out, uint32_t max) AG_SINCE_64;
    uint32_t (*adv_mtu)(void) AG_SINCE_64;
    bool     (*radio_on)(void) AG_SINCE_64;
} ag_ble_api_t;

/* ------------------------------------------------------------------------ */
/* power - how hard the machine is being driven, and who gets told          */
/* ------------------------------------------------------------------------ */

/*
 * ArgonOS does not save power behind an application's back, and it does not let
 * an application stop it either.  Which of those two matters more depends on
 * who asked, so a transition carries that with it.
 *
 *   AG_POWER_AUTO - the system noticed nobody was using it.  Advisory: every
 *                   application is told, nothing is required of any of them,
 *                   and nothing is ended.  It also refuses to do the part that
 *                   would break something - see AG_POWER_FIT_FULL_ONLY below -
 *                   because saving power was never worth breaking work for.
 *
 *   AG_POWER_USER - a person typed it.  That is an order, not a proposal: an
 *                   application has the grace period to answer that it is fit
 *                   for the new mode, and one that does not is **ended**.
 *
 * The second rule sounds harsh and is the kind one.  The alternative is an
 * application that goes on running at a third of the clock it was written for:
 * an audio path that clicks, a controller that misses its deadline, a log with
 * nothing in it to say why.  A process that is stopped, with a line in the
 * journal naming it and its own reason, is a fault somebody can act on.
 *
 * So an application that means to survive `power eco` answers - which is one
 * call in a loop it already has - or says once, with declare(), that any mode
 * suits it.  An application that cannot work slowly says that instead, and is
 * ended rather than left to misbehave.
 */

/*
 * The ladder, and how much of the machine each rung gives up.  Ordered: a
 * larger value is less machine, and the system compares them that way.
 *
 * The first step down is different in kind from the rest, and the difference is
 * what makes it automatic.  On this family the processor runs from the PLL at
 * 240, 160 or 80 MHz, and the peripheral bus stays at 80 MHz through all three:
 * dropping to 160 changes how fast arithmetic happens and nothing else - no
 * bus, no baud rate, no divider anywhere.  It costs a third of the speed, and
 * what it can break is only work that was already close to the edge.
 *
 * So AG_POWER_CRUISE is taken on silence: unless some process has said it needs
 * the full clock, the system assumes two thirds of it will do.  The lower rungs
 * keep the opposite rule - there, silence is not consent and a person's command
 * ends what has not answered - because a third of the clock is a different
 * proposition, and because those rungs are only reached deliberately or after
 * minutes of nobody touching the machine.
 *
 * A system that would rather be asked than assume can invert the first rule
 * with [power] cruise_when = declared in SYSTEM.CFG, and then only processes
 * that declared AG_POWER_FIT_ANY let the machine cruise.
 */
typedef enum {
    AG_POWER_FULL = 0, /* the clock at its maximum, the screen lit         */
    AG_POWER_CRUISE,   /* a step down nobody objected to; 160 MHz here     */
    AG_POWER_ECO,      /* the clock pinned low                             */
    AG_POWER_DOZE,     /* the clock pinned low and the screen dark         */
} ag_power_mode_t;

typedef enum {
    AG_POWER_AUTO = 0, /* the idle timer: advisory, kills nothing          */
    AG_POWER_USER,     /* a person: mandatory, ends what cannot comply     */
} ag_power_cause_t;

typedef enum {
    AG_POWER_ANSWER_NONE = 0, /* has not answered this transition           */
    AG_POWER_OK,              /* fit: carrying on                           */
    AG_POWER_PARKED,          /* fit: stopped whatever needed the clock     */
    AG_POWER_UNFIT,           /* not designed for it; end me instead        */
} ag_power_answer_t;

/*
 * Said once instead of answered every time.  It survives until the process
 * does, and it is what the two kinds of application that never poll should
 * use: a tool that plainly does not care, and a realtime path that plainly
 * does.
 */
typedef enum {
    /* The default: I answer each transition myself.  On a transition a person
     * asked for, no answer means not fit, and the process is ended. */
    AG_POWER_FIT_ASK = 0,
    /* Any mode suits me; stop asking.  Never ended for a mode change. */
    AG_POWER_FIT_ANY,
    /* I need the full clock.  An automatic transition then leaves the clock
     * alone; one a person typed ends this process, and says whose reason it
     * was. */
    AG_POWER_FIT_FULL_ONLY,
} ag_power_fitness_t;

/*
 * Long enough for a sentence a person can act on ("22 kHz tract, 87% of a
 * core"), short enough that one row per process fits in the internal memory
 * this class of machine has left over.  Anything longer is truncated rather
 * than refused.
 */
#define AG_POWER_WHY_MAX 32

typedef struct {
    uint8_t mode;    /* ag_power_mode_t - what the machine is now          */
    uint8_t pending; /* what it is about to be; == mode when nothing is    */
    uint8_t cause;   /* ag_power_cause_t of the pending transition         */
    bool    screen_on;
    bool    pending_screen_on;

    /*
     * cpu_mhz is read from the machine each time and is the only field here
     * that is not a setting: where scaling is available it moves on its own
     * between the two numbers below.  min == max means the clock is pinned.
     */
    uint32_t cpu_mhz;
    uint32_t cpu_min_mhz;
    uint32_t cpu_max_mhz;

    /*
     * What the band will be if the pending transition goes through - the
     * numbers, not just the name of the mode, because the number is what an
     * application needs in order to answer.  A synthesiser that measured its
     * own load knows whether it fits in eighty megahertz; "eco" tells it
     * nothing.  Equal to the fields above when nothing is pending.
     */
    uint32_t pending_cpu_min_mhz;
    uint32_t pending_cpu_max_mhz;

    /*
     * Milliseconds left to answer, zero when nothing is pending.  An
     * application polling once a frame has tens of frames to decide in.  On an
     * AG_POWER_USER transition this is also how long it has to live if it does
     * not answer.
     */
    uint32_t grace_ms;
} ag_power_status_t;

typedef struct ag_power_api {
    uint32_t size;

    /* Cheap; meant to be called once round an application's own loop. */
    ag_err_t (*status)(ag_power_status_t *out);

    /*
     * Answer the pending transition.  `why` is for AG_POWER_UNFIT and is what
     * the person at the console is shown; NULL otherwise.  -AG_ENOENT when
     * nothing is pending, which is the normal answer to a late poll.
     */
    ag_err_t (*answer)(ag_power_answer_t a, const char *why);

    /*
     * A standing answer, for an application that would rather say once than
     * answer every time.  `why` is shown by `power` and in the journal when a
     * declaration of AG_POWER_FIT_FULL_ONLY costs this process its life.
     *
     * AG_POWER_FIT_FULL_ONLY takes effect before this call returns: if the
     * system was cruising, the clock is back at its maximum by the time the
     * application does anything else.  That is the point of declaring it in the
     * first line of main rather than answering later - the first buffer is as
     * real as the thousandth.
     *
     * It goes when the process does, like every other resource, so a program
     * that crashes cannot leave the machine pinned at full speed for ever.
     */
    ag_err_t (*declare)(ag_power_fitness_t fitness, const char *why);
} ag_power_api_t;

/* ------------------------------------------------------------------------ */
/* wifimon - promiscuous capture and raw 802.11 injection (ABI 0.38)        */
/* ------------------------------------------------------------------------ */

/*
 * The radio on no network at all: turned to a channel, handing up every frame
 * it carries, and putting frames of the application's own making into the air.
 * This is the app-facing side of the same primitives the shell's `mon` uses -
 * capture and inject, nothing that knows what a beacon or a deauth is.  What a
 * frame means, and whether one ought to be sent, is the application's to decide,
 * the way the shell decides it for a person.
 *
 * api->wifimon is NULL unless the build set CONFIG_ARGON_NET_WIFI_MON, which is
 * off by default: a board that forges frames is a build-time choice, so the ABI
 * slot is one too.  An application probes `if (ag_api()->wifimon)` and adapts.
 */

/* Which kinds of frame are handed up, a mask for filter(); they combine. */
#define AG_WIFIMON_MGMT 0x1u /* beacons, probes, auth, deauth, assoc         */
#define AG_WIFIMON_CTRL 0x2u /* RTS/CTS/ACK and the rest of the fabric       */
#define AG_WIFIMON_DATA 0x4u /* the frames that actually carry something      */
#define AG_WIFIMON_MISC 0x8u /* everything the radio could not classify       */
#define AG_WIFIMON_ALL  0xfu

#define AG_WIFIMON_TX_MAX 1500u /* the largest raw frame this layer injects    */
#define AG_WIFIMON_SNAP   128u  /* how much of a frame recv() can hand back    */

/* Index into the counters[] array from ag_wifimon_api_t.counters(). */
enum {
    AG_WIFIMON_C_TOTAL = 0,
    AG_WIFIMON_C_MGMT,
    AG_WIFIMON_C_CTRL,
    AG_WIFIMON_C_DATA,
    AG_WIFIMON_C_MISC,
    AG_WIFIMON_C_N
};

/*
 * What recv() reports about the frame it hands back, beside the bytes: how
 * strong it was, which channel it came in on, and its real length on the air -
 * which may be larger than the prefix recv() could copy (AG_WIFIMON_SNAP).
 */
typedef struct {
    int8_t   rssi;
    uint8_t  channel;
    uint32_t length;
} ag_wifimon_frame_t;

typedef struct ag_wifimon_api {
    uint32_t size;

    /* Enter/leave promiscuous mode.  start() puts the radio on no network and
     * needs it powered; a joined station leaves its network here. */
    ag_err_t (*start)(void);
    ag_err_t (*stop)(void);

    /* The one channel the receiver hears; 1..14.  Sweep by setting each. */
    ag_err_t (*channel)(uint8_t primary);
    uint8_t  (*channel_get)(void);

    /* Which frame types reach recv() at all; a mask of AG_WIFIMON_* bits. */
    ag_err_t (*filter)(uint32_t mask);

    /*
     * Pop one captured frame into `buf` (up to `max`, at most AG_WIFIMON_SNAP
     * bytes are kept per frame).  Returns the byte count, or -AG_EAGAIN when
     * nothing arrived within timeout_ms (0 polls).  `meta`, when not NULL, gets
     * the rssi/channel and the frame's real length.
     */
    int32_t (*recv)(void *buf, uint32_t max, ag_wifimon_frame_t *meta,
                    uint32_t timeout_ms);

    /*
     * Put one raw frame on the current channel: a complete 802.11 frame without
     * the trailing FCS, which the radio appends.  Returns when the frame is
     * handed to the radio, not when anything received it.
     */
    ag_err_t (*tx_raw)(const void *frame, uint32_t len);

    /* Running frame counts by type (AG_WIFIMON_C_* index it) and how many
     * captured frames were dropped because the ring was full. */
    void     (*counters)(uint32_t out[AG_WIFIMON_C_N]);
    uint32_t (*dropped)(void);
} ag_wifimon_api_t;

/* ------------------------------------------------------------------------ */
/* wifi - station, access point and ESP-NOW for applications (ABI 0.39)      */
/* ------------------------------------------------------------------------ */

/*
 * The radio as a network, not as raw air.  wifimon (above) is the receiver on
 * one channel and the frame forge; this is the rest of what the shell's `wifi`
 * and `espnow` do - find the networks in reach and join one, offer a network of
 * the board's own, or throw datagrams straight at another board.  It is the same
 * port underneath (argon/port/wifi.h, argon/port/espnow.h); this is the
 * feature-probed, GPL-free face of it an application links against.
 *
 * One radio, so the usual exclusions hold and the port enforces them: a scan is
 * -AG_EBUSY while an association is in flight, the access point is forced onto a
 * joined station's channel, and ESP-NOW rides whatever channel the radio is on.
 *
 * Bringing the radio up costs a ~36 KB contiguous slice of internal RAM on a
 * board with about sixty free, so an application that means to use the radio is
 * usually launched after `wifi on` has already raised it - start() here is the
 * same bring-up and will fail -AG_ENOMEM from inside a large resident app, the
 * way it does for wifimon.  scan/connect/ap_start/espnow_start all raise the
 * radio if it is down, so start() is only needed to raise it without doing
 * anything else yet.
 */

/* ESP-NOW limits, mirroring the port. */
#define AG_WIFI_ESPNOW_MAX 250 /* one datagram's payload, bytes              */
#define AG_WIFI_ESPNOW_KEY 16  /* an encryption key, exactly this many bytes */

/* What the access-point half is offering, when one is up. */
typedef struct {
    bool     on;
    char     ssid[AG_WIFI_SSID_MAX + 1];
    uint8_t  channel;
    bool     hidden;
    bool     secured;    /* WPA2 with a key, not open                        */
    uint32_t clients;    /* stations associated right now                    */
    uint32_t ip;         /* the board's own address on it, host-order IPv4   */
} ag_wifi_ap_status_t;

typedef struct ag_wifi_api {
    uint32_t size;

    /* ---- station ---- */

    /* Power the radio on, joined to nothing.  Idempotent; -AG_ENOMEM when the
     * ~36 KB the driver needs is not free (see the note above). */
    ag_err_t (*start)(void);
    /* Power the radio off and give its memory back. */
    ag_err_t (*stop)(void);

    /*
     * Block a second or two and fill `out` with up to `max` networks; `found`
     * gets the number seen, which may exceed `max`.  Raises the radio if it is
     * down.  -AG_EBUSY while an association attempt is in flight.
     */
    ag_err_t (*scan)(ag_wifi_ap_t *out, uint32_t max, uint32_t *found);

    /*
     * Join a network.  Returns as soon as the attempt is made, not when it has
     * succeeded - poll status() (or net->ready() for an address).  bssid NULL
     * joins any access point of that name; six bytes pin one.  An empty pass
     * for the network already set means the key already held, not no key.
     */
    ag_err_t (*connect)(const char *ssid, const char *pass,
                        const uint8_t bssid[6]);
    ag_err_t (*disconnect)(void);
    ag_err_t (*status)(ag_wifi_status_t *out);

    /* ---- access point (NULL unless CONFIG_ARGON_NET_WIFI_AP) ---- */

    /*
     * Offer a network of the board's own.  Raises the radio if it is down.  An
     * empty pass is an open network; a key is 8..63 characters and shorter is
     * -AG_EINVAL.  channel 0 picks one; while also joined to a network the
     * point is forced onto that network's channel (ap_status reports which).
     */
    ag_err_t (*ap_start)(const char *ssid, const char *pass, uint8_t channel,
                         bool hidden);
    ag_err_t (*ap_stop)(void);
    ag_err_t (*ap_status)(ag_wifi_ap_status_t *out);

    /* ---- ESP-NOW (NULL unless CONFIG_ARGON_NET_ESPNOW) ---- */

    /*
     * Board-to-board datagrams, no network between them.  start() needs the
     * radio up (it raises it) and adds the broadcast peer.  self() is the
     * board's own address the other end must peer_add.  A frame is at most
     * AG_WIFI_ESPNOW_MAX bytes; longer is -AG_EINVAL.  A destination must be a
     * peer first (peer_add, or the broadcast peer).  peer_add channel 0 means
     * the channel the radio is on; key NULL is an open peer, else exactly
     * AG_WIFI_ESPNOW_KEY bytes.  recv() pops one waiting datagram into `buf`
     * (its sender into `mac`), returning the byte count or -AG_EAGAIN when
     * none arrived within timeout_ms (0 polls); dropped() is how many the ring
     * had to discard.
     */
    ag_err_t (*espnow_start)(void);
    ag_err_t (*espnow_stop)(void);
    ag_err_t (*espnow_self)(uint8_t out[6]);
    ag_err_t (*espnow_peer_add)(const uint8_t mac[6], uint8_t channel,
                                const uint8_t *key);
    ag_err_t (*espnow_peer_del)(const uint8_t mac[6]);
    ag_err_t (*espnow_send)(const uint8_t mac[6], const void *data,
                            uint32_t len);
    int32_t  (*espnow_recv)(uint8_t mac[6], void *buf, uint32_t max,
                            uint32_t timeout_ms);
    uint32_t (*espnow_dropped)(void);
} ag_wifi_api_t;

/* ------------------------------------------------------------------------ */
/* sdr - the receiver's raw samples (ABI 0.83)                              */
/* ------------------------------------------------------------------------ */

/*
 * What the converter behind the antenna saw, before any modem looked at it.
 * Snapshots with gaps between them, not a stream, and receive only.
 *
 * One sample is one word: I in bits 0-9, Q in bits 10-19, both signed.  The
 * original ESP32 hears the band mirrored: a signal x MHz above the channel's
 * centre is at -x MHz in the samples.
 */
#define AG_SDR_MAX_SAMPLES 8188u

static inline int32_t ag_sdr_i(uint32_t w) { return (int32_t)(w << 22) >> 22; }
static inline int32_t ag_sdr_q(uint32_t w) { return (int32_t)(w << 12) >> 22; }

typedef struct ag_sdr_api {
    uint32_t size;

    /*
     * Take the receiver, centred on Wi-Fi channel 1..13 (2407 + 5 x channel
     * MHz).  It needs the radio to itself and 32 KB at one of two addresses
     * the chip dictates.  -AG_EBUSY: Wi-Fi is on, or another process has it.
     * -AG_ENOMEM: something is in both places, or the radio's own ~35 KB are
     * not there.  A process that ends gives it back.
     */
    ag_err_t (*start)(uint8_t channel);
    /* Everything back: the radio off, the memory free. */
    void (*stop)(void);

    /*
     * Record n samples (256..AG_SDR_MAX_SAMPLES) at msps = 80, 40 or 16
     * million a second.  *iq is good until the next capture or stop.
     */
    ag_err_t (*capture)(uint32_t n, uint32_t msps, const uint32_t **iq);
} ag_sdr_api_t;

/* ------------------------------------------------------------------------ */
/* cam - a DVP image sensor's frames (ABI 0.41)                             */
/* ------------------------------------------------------------------------ */
/*
 * The thin half of a camera: the chip's LCD_CAM peripheral and its DMA, which
 * cannot be reached from a .SYS through io and so live in the image.  The other
 * half - which sensor is on the wires, its register tables, its SCCB init - is
 * a loadable driver that configures this transport and reads frames from it.
 * That split keeps the sensor zoo out of the firmware: a new sensor is a new
 * .SYS, not a rebuild.
 */

/* Pixel formats the transport delivers.  RGB565 is what a sensor without a
 * JPEG engine (the GC2145 on the S3 CAM board) gives; the encoder, if any, is
 * the application's, not the firmware's. */
typedef enum {
    AG_CAM_FMT_RGB565 = 0,
} ag_cam_fmt_t;

/* A sensor's DVP wiring, as the driver knows it.  Pin < 0 means "none". */
typedef struct {
    int16_t  xclk;      /* clock the chip drives out to the sensor           */
    int16_t  pclk;      /* pixel clock the sensor drives back                */
    int16_t  vsync;
    int16_t  href;      /* also called DE, data enable                       */
    int16_t  data[8];   /* D0..D7                                            */
    uint32_t xclk_hz;   /* XCLK frequency, e.g. 20000000                     */
} ag_cam_pins_t;

typedef struct ag_cam_api {
    uint32_t size;

    /*
     * Bring the transport up for a sensor already (or about to be) set to this
     * format and size.  Allocates the frame buffer in PSRAM, generates XCLK,
     * starts DMA.  The driver calls this once it has the sensor talking.
     */
    ag_err_t (*configure)(const ag_cam_pins_t *pins, ag_cam_fmt_t fmt,
                          uint32_t width, uint32_t height);

    /*
     * One captured frame.  Blocks up to timeout_ms for the next one; the
     * returned pointer is the PSRAM frame buffer and is valid until the next
     * capture().  NULL on timeout or error; *len is the bytes received.
     */
    const uint8_t *(*capture)(size_t *len, uint32_t timeout_ms);

    /* Stop DMA, free the buffer and the peripheral. */
    void (*stop)(void);
} ag_cam_api_t;

/* ------------------------------------------------------------------------ */
/* clu - one program on every core of every node (ABI 0.52)                 */
/* ------------------------------------------------------------------------ */
/*
 * WHAT THIS IS, AND WHAT IT DELIBERATELY IS NOT.
 *
 * Everything the cluster had before this moved whole PROGRAMS: `run` hands a
 * program to the node that can serve it, its file stays here, its devices are
 * reachable from there.  That gives every program a core; it does not give one
 * program the cores of the other board.  This does.
 *
 * It is NOT api->task->create across the wire, and the difference is not an
 * implementation detail to be closed later.  A thread in the ordinary sense is
 * a stack and a program counter sharing one address space with its siblings -
 * it reaches a global by name, a pointer means the same thing in every one of
 * them.  Between two boards there is no such space.  A cache line fetched over
 * this wire costs tens of microseconds against 1.26 for the worst local miss,
 * so a shared-memory illusion here would not be slower in the way that
 * profiling finds, it would be slower in the way that makes the machine
 * useless.  That measurement is why this interface passes MESSAGES and has no
 * call that dereferences anything on another board.
 *
 * So: a thread here runs a NAMED ENTRY of the same program, on some node, with
 * a stack of its own and no memory in common with its siblings, and the only
 * way it exchanges anything with them is send/recv.
 *
 * WHAT IT COSTS, so the caller can decide before it builds the wrong thing.
 * Every byte a thread is given and every byte it answers with crosses the wire
 * at whatever link->info() reports.  On the measured UART - 1.13 MB/s of
 * payload at 16 Mbaud - a byte is 0.88 microseconds, which is about 210 cycles
 * of a 240 MHz core.  A piece of work must therefore be worth more than ~210
 * cycles for each byte it carries in and out, or it was cheaper to do at home;
 * and it must be big enough that the round trip (milliseconds, not
 * microseconds) disappears into it.  Both numbers are readable at run time -
 * nodes() gives the cores, the link's info() and stats() give the rest - so a
 * program that wants to decide for itself can, and grind.axe does.
 *
 * WHAT SHAPE OF WORK FITS.  The one that carries little and computes much:
 * filter fitting, convolution, a rendered tile, a compressed frame, a search.
 * The one that does not is a stream with a deadline shorter than the trip - a
 * 44.1 kHz audio frame is 0.73 ms and the trip is several - and for that the
 * answer is not this interface but a one-way pipeline, each node a stage.
 *
 * THE RULES, all four of which are arbitrary only in their limits:
 *
 *   - Exactly one program on a node may hold a job at a time.  The second gets
 *     -AG_EBUSY.  A node hosts one worker process per job, processes are
 *     capped at four, and a cluster that silently ran out of them mid-spawn
 *     would be worse than one that says no at the start.
 *   - Only the thread that started the job (tid 0, "the master") may spawn.
 *     Every thread may send to every other.  Nested spawning needs routing
 *     that two nodes and one wire cannot exercise, so it is refused rather
 *     than written blind.
 *   - A message is at most AG_CLU_MSG_MAX and arrives whole or not at all.
 *     The wire splits and reassembles it; the caller never sees a fragment.
 *   - A worker that is still running when the master ends is stopped with it.
 *     A job outliving the program that owns it is a leak on somebody else's
 *     board, which is the hardest kind to find.
 */

/* Longest entry-point name, including the terminator. */
#define AG_CLU_ENTRY_MAX 16u

/*
 * The largest single message.  Big enough for a block of audio, a tile of
 * pixels or a row of coefficients; small enough that a node's mailboxes cannot
 * eat the heap.  A buffer of this size always fits whatever recv() has.
 */
#define AG_CLU_MSG_MAX 4096u

/* Threads in one job, master included, over all nodes. */
#define AG_CLU_THREADS_MAX 16u

typedef int32_t ag_clu_tid_t;

/* The master, always, on whichever node started the job. */
#define AG_CLU_MASTER ((ag_clu_tid_t)0)

/* As `node` to spawn(): let the system choose, or insist on this board. */
#define AG_CLU_ANY   (-1)
#define AG_CLU_LOCAL (-2)

typedef struct ag_clu_node {
    char     name[16];  /* what the node calls itself; see ag_node_name()   */
    uint8_t  cores;     /* how many this board has                          */
    uint8_t  here;      /* 1 when this entry is the board asking            */
    uint16_t threads;   /* of this job, running there now                   */
    uint32_t cpu_hz;
} ag_clu_node_t;

/*
 * A thread's body.  `self` is its own tid, so it can say where an answer came
 * from; `arg` is the blob spawn() was given, valid only for this call.
 *
 * Returning ends the thread.  There is no return value on purpose: a result
 * that fits in an int is a result that should have been a message, and one
 * that does not would have needed a second mechanism to carry it.  Send what
 * you computed to whoever asked for it, then return.
 */
typedef void (*ag_clu_fn)(ag_clu_tid_t self, const void *arg, uint32_t len);

typedef struct ag_clu_entry {
    const char *name;
    ag_clu_fn   fn;
} ag_clu_entry_t;

typedef struct ag_clu_api {
    uint32_t size;

    /*
     * The nodes this job may use, `here` first.  Returns how many were written,
     * or how many there are when `out` is NULL.  One means this board is alone,
     * which is not an error and is the answer on most boards most of the time.
     */
    int32_t (*nodes)(ag_clu_node_t *out, uint32_t max);

    /*
     * Declare this program's entry points, and find out which half of the job
     * this copy of it is.
     *
     * FALSE means "you are the master": the table is registered, spawn() will
     * work, carry on with ag_main.
     *
     * TRUE means this copy was started by another node to serve its share of a
     * job, and by the time it returns that share is finished - the call blocks,
     * running whatever threads were asked for, until the job ends.  The right
     * response is to return from ag_main without doing anything else, and the
     * idiom is one line:
     *
     *     if (ag_clu_start(k_entries, 2)) return 0;
     *
     * `tab` must stay valid for as long as the job does; a static array is the
     * normal answer.  The names are matched exactly and are case sensitive.
     */
    bool (*start)(const ag_clu_entry_t *tab, uint32_t n);

    /*
     * Start one thread running `entry`, on `node` - an index from nodes(), or
     * AG_CLU_ANY to be placed, or AG_CLU_LOCAL to stay here.  Returns its tid,
     * or a negative error; -AG_EPERM from anything but the master.
     *
     * `arg` is copied and must be small - one wire message, so at most a couple
     * of hundred bytes; it is for what the thread needs to know, not for what
     * it is to work on.  Anything larger is a send() after the spawn, which
     * costs nothing extra and does not make start-up wait for a big transfer.
     */
    ag_clu_tid_t (*spawn)(int32_t node, const char *entry, const void *arg,
                          uint32_t len);

    /*
     * One message to one thread, wherever it is.  Blocks up to timeout_ms if
     * the far mailbox is full - that is back-pressure and not an error - and
     * answers -AG_ETIMEDOUT if it stays full, -AG_ENOENT if the thread has
     * ended, -AG_ERANGE above AG_CLU_MSG_MAX.
     */
    ag_err_t (*send)(ag_clu_tid_t dst, const void *buf, uint32_t len,
                     uint32_t timeout_ms);

    /*
     * The next message for the calling thread.  Returns its length and fills
     * *from with the sender, -AG_EAGAIN when none arrived in time.
     *
     * A message too big for `cap` is NOT discarded: recv answers -AG_ERANGE and
     * leaves it at the head, so a caller that was given something unexpected
     * can ask again with room for it rather than lose it.  A buffer of
     * AG_CLU_MSG_MAX can never see that error.
     */
    int32_t (*recv)(ag_clu_tid_t *from, void *buf, uint32_t cap,
                    uint32_t timeout_ms);

    /*
     * Wait for a thread to return.  -AG_ETIMEDOUT while it still runs.
     * Joining one that has already finished succeeds at once; joining one that
     * never existed is -AG_ENOENT.
     */
    ag_err_t (*join)(ag_clu_tid_t t, uint32_t timeout_ms);

    /* The calling thread's own tid.  AG_CLU_MASTER in ag_main of the master. */
    ag_clu_tid_t (*self)(void);

    /*
     * End the job: stop every worker, on every node, and forget the threads.
     * Called for you when the master's process ends, so a program that simply
     * returns leaves nothing behind; call it yourself to run a second job.
     */
    void (*done)(void);

    /*
     * THE BOARDS BEYOND THE ONES `nodes` LISTS.
     *
     * A leaf holds one wire and therefore has one neighbour, so `nodes` answers
     * "only me and the one next door" while a third board is running two hops
     * away.  The middle knows that and says so on the wire (net/nodeclu.c), and
     * this is how it is read: `out` receives the far boards, `via` the index of
     * the wire each one is seen through, and the return is how many there are
     * (or, with `out` NULL, how many there are).
     *
     * DELIBERATELY NOT PART OF `nodes`, and the reason is not tidiness: every
     * caller that PLACES work walks `nodes` - spawn(AG_CLU_ANY) picks the board
     * with the most cores - and a frame carries no destination yet, so a thread
     * aimed at a board two hops away would be started on the neighbour in hand.
     * So these are shown and not used.
     *
     * NEW, SO TEST `size` (or AG_HAS) BEFORE CALLING IT: a kernel built before
     * this field reports it as absent, not as NULL.
     */
    int32_t (*peers_seen)(ag_clu_node_t *out, int32_t *via, uint32_t max);
} ag_clu_api_t;

/* ------------------------------------------------------------------------ */
/* usbd - the board as a USB device, on demand (ABI 0.55)                   */
/* ------------------------------------------------------------------------ */
/*
 * The USB-OTG peripheral as a mass-storage DEVICE, owned by an application for
 * a session.  The port does only what an application cannot: install TinyUSB,
 * cycle the one internal PHY away from the USB-Serial-JTAG console and back,
 * and forward the TinyUSB MSC callbacks to a table the application registers
 * below.  The application owns everything else - which block device is lent
 * (it reads /dev/sd0 itself), read-only versus writable, the stop condition,
 * and what is printed - so nothing in the kernel has a policy about any of it.
 *
 * The callbacks in ag_usbd_msc_cbs_t are the application's own functions; the
 * port calls them from TinyUSB's task.  They must not block and must not be
 * re-entered, exactly like an interrupt handler - the port serialises the MSC
 * command stream, but a callback that sleeps would stall the USB task and lose
 * the host.  Stage 1 is read-only: the application's write10 answers 0 and its
 * is_writable answers false, so the host mounts the volume read-only.
 */

/*
 * One mass-storage LUN's worth of behaviour, all of it the application's.
 *
 * `capacity` must fill *block_count and *block_size (in bytes) and return 0;
 * `read10` copies bufsize bytes of the volume starting at (lba * block_size +
 * offset) into `buf` and returns the byte count; `write10` is the same in the
 * other direction and is expected to return 0 in stage 1.  `is_writable` gates
 * the host's own write path; `unit_ready` is the media-present probe (return
 * false and the host sees an empty slot).  `start_stop` is the SCSI START STOP
 * UNIT command - `start` loads, `eject` is the host asking the media to go -
 * and `mounted`/`unmounted` are host attach and detach (USB unplug).  Any
 * pointer may be NULL, and the port then supplies a safe no-op default.
 */
typedef struct ag_usbd_msc_cbs {
    int32_t (*capacity)(uint32_t lun, uint32_t *block_count,
                        uint32_t *block_size);
    int32_t (*read10)(uint32_t lun, uint32_t lba, uint32_t offset, void *buf,
                      uint32_t bufsize);
    int32_t (*write10)(uint32_t lun, uint32_t lba, uint32_t offset,
                       const void *buf, uint32_t bufsize);
    bool    (*is_writable)(uint32_t lun);
    bool    (*unit_ready)(uint32_t lun);
    bool    (*start_stop)(uint32_t lun, bool start, bool eject);
    void    (*mounted)(void);
    void    (*unmounted)(void);
} ag_usbd_msc_cbs_t;

/* What status() reports: is the device up, and has a host attached. */
typedef struct {
    bool up;      /* TinyUSB installed, PHY taken from the console            */
    bool mounted; /* a host has enumerated and attached                       */
} ag_usbd_status_t;

typedef struct ag_usbd_api {
    uint32_t size;

    /*
     * Take the PHY and become a USB device with the callbacks in `cbs`.  The
     * console is gone from its USB port from the moment this succeeds until
     * stop() - there is no way to have both, so this is stated to the operator
     * before it happens.  -AG_EBUSY when the device is already up.
     */
    ag_err_t (*start)(const ag_usbd_msc_cbs_t *cbs);

    /*
     * Tear the device down and restore the USB-Serial-JTAG console.  The
     * callback table is cleared first, so an application that dies mid-session
     * cannot leave the port calling its freed code.  A no-op when not up.
     */
    ag_err_t (*stop)(void);

    ag_err_t (*status)(ag_usbd_status_t *out);
} ag_usbd_api_t;

/* ------------------------------------------------------------------------ */
/* usbnet - the board as a USB network card for a PC (ABI 0.80)              */
/* ------------------------------------------------------------------------ */
/*
 * The board plugged into a computer is a wired network adapter over there
 * (CDC-NCM: Windows 10 and 11, Linux and macOS have the driver), and what is
 * behind the adapter is this board's Wi-Fi station.  Frames pass both ways
 * untouched, so the computer takes its address from the network the board
 * joined, as if it were plugged into that router.  USB has no class for a
 * wireless adapter - every Wi-Fi stick needs a vendor driver - and an Ethernet
 * one needs none, which is why the network is chosen on the board (`wifi scan`,
 * `wifi connect`) and the computer sees only a cable that is in or out.
 *
 * The session takes the board's one USB port from the USB-Serial-JTAG console,
 * and the console moves onto a serial port the same device publishes beside
 * the adapter, so the shell is still there - on a new COM port.  Opening that
 * port at 1200 baud restarts the chip into its ROM download mode, which is how
 * a board whose USB is now a network card is flashed without its BOOT button.
 *
 * While the session runs, the station belongs to the computer: frames for it
 * go down the USB and none reach this board's own IP stack (the two would share
 * one MAC address, and a router keeps one lease per address).  The board's own
 * network services are therefore unreachable over the station until stop().
 */
typedef struct {
    bool     up;        /* the session runs: the PHY is ours, not the console's */
    bool     host;      /* a computer has enumerated and configured the device  */
    bool     card;      /* that computer has the network adapter switched on    */
    bool     link;      /* the adapter's cable is "in": the station associated  */
    bool     console;   /* a program over there has the serial port open        */
    uint8_t  mac[6];    /* the adapter's address - the station's                */
    uint32_t to_air;     /* frames from the computer sent on the radio           */
    uint32_t to_air_drop;/* ... refused: no network, or the radio's queue full   */
    uint32_t to_usb;     /* frames from the radio passed to the computer         */
    uint32_t to_usb_drop;/* ... dropped: adapter off, or the USB not keeping up  */
    uint32_t bad_blocks; /* transfer blocks from the computer that did not parse */
    /* The USB side of "to USB", for when it stops: blocks sent, transfers the
     * stack refused to start, blocks waiting, whether one is out and whether
     * the stack agrees, and how often the computer switched the adapter. */
    uint32_t in_blocks;
    uint32_t in_refused;
    uint8_t  in_waiting;
    bool     in_busy;
    bool     in_ep_busy;
    uint8_t  alt_sets;
    /* The board's own address on the USB side - 192.168.7.1, where a page
     * can be served whatever the radio is doing - or zeros when it has none.
     * While no network is joined the board also hands the computer an
     * address of its own (192.168.7.2-20); once one is, the computer's
     * address comes from the router and 192.168.7.1 still answers. */
    uint8_t  page_ip[4];
} ag_usbnet_status_t;

typedef struct ag_usbnet_api {
    uint32_t size;

    /*
     * Take the USB from the console, become the adapter plus its serial port,
     * and move the console onto that port.  Does not join a network: the
     * adapter's cable follows the station.  -AG_EBUSY when already up,
     * -AG_ENODEV when the radio is off (`wifi on` first).
     */
    ag_err_t (*start)(void);

    /* Give the station's frames back, tear the device down, and put the
     * console back on USB-Serial-JTAG.  A no-op when not up. */
    ag_err_t (*stop)(void);

    ag_err_t (*status)(ag_usbnet_status_t *out);

    /*
     * Join a network and remember it in SYSTEM.CFG, exactly as `wifi connect`
     * does - the page that chooses the network is a second front end to the
     * same setting, so it writes it the same way rather than an application
     * being given the system's file.  `pass` NULL or "" on the network already
     * written down means its key.  Returns when the attempt has started; the
     * station's state says how it went.
     */
    ag_err_t (*join)(const char *ssid, const char *pass);
} ag_usbnet_api_t;

/* ------------------------------------------------------------------------ */
/* Root table                                                               */

/* ------------------------------------------------------------------------ */
/* Raw flash stores                                                         */
/* ------------------------------------------------------------------------ */

/*
 * A partition an application may use as its own storage, with no filesystem
 * in the way: it reads, writes and erases bytes at offsets, and it may ask
 * for a span to appear in the address space so that reading costs a load
 * instruction instead of a call.
 *
 * This exists because a game's art, a synthesiser's samples and a logger's
 * ring all want the same thing - a few megabytes of flash that survive a
 * reboot and can be read without copying - and none of them wants a
 * filesystem's directories, names or write amplification.
 *
 * Only partitions of type data with subtype 0x41 can be opened.  That is
 * deliberate and it is the whole safety story: C: (littlefs), nvs and the
 * firmware itself are all excluded, so a wrong label cannot destroy the
 * machine's configuration or the OS.  Add a store to the partition table to
 * create one; see partitions_16mb.csv.
 *
 * What the hardware costs, because it decides how a store may be used:
 *
 *   - reading is cheap, and mapped reading is nearly free: the bytes go
 *     through the same cache the processor's own code does.
 *   - writing needs the sector erased first, tens of milliseconds for each
 *     4 KB, and on this class of part the cache is DISABLED while an erase or
 *     a program runs.  Everything executing from flash stops for that time.
 *
 * So a store is filled at a moment the program is already standing still - a
 * level load, a startup, an explicit save - and read during the parts that
 * have to be smooth.  A write in an animation loop will be visible as a
 * freeze, and no amount of buffering hides it.
 */
typedef const void *ag_store_t;     /* an open store, NULL when there is none */
typedef uintptr_t   ag_store_map_t; /* a live mapping, 0 when there is none   */

typedef struct ag_store_api {
    uint32_t size;

    /*
     * Open the store with this label, or NULL when the partition table has no
     * such raw store.  The handle is a description, not a lock: opening the
     * same store twice is allowed and the two callers share the bytes.
     */
    ag_store_t (*open)(const char *label);

    /* Bytes in the store, and the granularity erase() works in (4096 here). */
    uint64_t (*bytes)(ag_store_t s);
    uint32_t (*erase_size)(ag_store_t s);

    ag_err_t (*read)(ag_store_t s, uint64_t off, void *buf, size_t len);

    /*
     * Write bytes that have already been erased.  Flash only clears bits, so
     * writing over live data without erasing first gives the AND of the two,
     * silently: erase the span, then write it.
     */
    ag_err_t (*write)(ag_store_t s, uint64_t off, const void *buf, size_t len);

    /* Erase whole sectors.  off and len must be multiples of erase_size(). */
    ag_err_t (*erase)(ag_store_t s, uint64_t off, size_t len);

    /*
     * Put a span in the address space, read only, and hand back a pointer to
     * it.  Nothing is copied and no memory is spent: the pointer reaches
     * flash through the cache.
     *
     * It can fail even when the store is fine - the address window for mapped
     * flash is finite and shared with everything else mapped - so a caller
     * that needs to work either way should fall back to read() rather than
     * treat AG_ERR_NOMEM as fatal.  Unmap what is no longer needed.
     */
    ag_err_t (*map)(ag_store_t s, uint64_t off, size_t len, const void **addr,
                    ag_store_map_t *out);
    void (*unmap)(ag_store_map_t h);
} ag_store_api_t;

/* ------------------------------------------------------------------------ */
/* ABI 0.71: the maths behind a signature                                     */
/* ------------------------------------------------------------------------ */
/*
 * An application cannot have a crypto library: Monocypher is 46 KB of C, and
 * an image has 64 KB of code for everything it does.  The shop was carrying
 * its own copy - 11 KB of the 39 KB it spent - to check three Ed25519
 * signatures.  So the maths lives in the kernel, once, and this table is how
 * an image reaches it.
 *
 * The state structs are the caller's, not the kernel's: a signature is checked
 * over a file that does not fit in a buffer, so the hash has to go in chunks,
 * and the kernel keeps no per-application memory.  Their layout is the ABI -
 * these types are the ones the kernel itself hashes with, so a mismatch is a
 * compile error inside the kernel rather than a wrong digest at run time.
 *
 * NULL when the build set CONFIG_ARGON_ENABLE_CRYPTO=n (a board with no room),
 * so a caller must probe: AG_HAS(ag_api()->crypto, ed25519_verify).  What is
 * checked is RFC 8032 Ed25519, and the two hashes of FIPS 180-4.
 */
typedef struct {
    uint32_t h[8];
    uint64_t bytes;   /* total input, for the length padding                 */
    uint8_t  buf[64];
    uint32_t have;    /* bytes sitting in buf                                */
} ag_sha256_t;

typedef struct {
    uint64_t hash[8];
    uint64_t input[16];
    uint64_t input_size[2];
    size_t   input_idx;
} ag_sha512_t;

typedef struct ag_crypto_api {
    uint32_t size;

    void (*sha256_init)(ag_sha256_t *c);
    void (*sha256_update)(ag_sha256_t *c, const void *data, size_t len);
    void (*sha256_final)(ag_sha256_t *c, uint8_t out[32]);

    void (*sha512_init)(ag_sha512_t *c);
    void (*sha512_update)(ag_sha512_t *c, const void *data, size_t len);
    void (*sha512_final)(ag_sha512_t *c, uint8_t out[64]);

    /*
     * True when `sig` is `pub`'s signature over the `len` bytes at `msg`.
     * Written in the order a person says it - the signature, the message, the
     * key - and not in Monocypher's (sig, pub, msg, len), which is the sort of
     * thing that gets passed backwards exactly once.
     */
    bool (*ed25519_verify)(const uint8_t sig[64], const void *msg, size_t len,
                           const uint8_t pub[32]);

    /*
     * ABI 0.84: `len` bytes from the chip's generator, good enough for a key.
     * The generator is fed by the radio when one is on and by the chip's own
     * oscillators when it is not; it does not block and it does not fail.
     */
    void (*random)(void *buf, size_t len) AG_SINCE_84;
} ag_crypto_api_t;

/* ------------------------------------------------------------------------ */

typedef struct ag_api {
    uint32_t size;
    uint16_t abi_major;
    uint16_t abi_minor;

    const ag_sys_api_t  *sys;
    const ag_mem_api_t  *mem;
    const ag_fs_api_t   *fs;
    const ag_con_api_t  *con;
    const ag_inp_api_t  *inp;
    const ag_gfx_api_t  *gfx;
    const ag_dev_api_t  *dev;
    const ag_io_api_t   *io;
    const ag_time_api_t *time;
    const ag_task_api_t *task;
    const ag_proc_api_t *proc;
    const ag_cfg_api_t  *cfg;

    /* NULL when the profile has no networking. */
    const ag_net_api_t *net;

    /* ABI 0.14+: PCM out (built-in pcmnull; virt/I2S via .SYS). */
    const ag_audio_api_t *audio;

    /* ABI 0.34+: BLE for applications - NULL unless the build has the BLE
     * peripheral (CONFIG_ARGON_BLE_PERIPHERAL).  Small on purpose: enough for a
     * MIDI controller, not a general GATT toolkit. */
    const ag_ble_api_t *ble;

    /* ABI 0.35+: the clock, the screen, and being told before they change. */
    const ag_power_api_t *power;

    /* ABI 0.38+: promiscuous capture and raw 802.11 injection - NULL unless
     * the build set CONFIG_ARGON_NET_WIFI_MON (off by default). */
    const ag_wifimon_api_t *wifimon;

    /* ABI 0.39+: station, access point and ESP-NOW - NULL on a board with no
     * radio (CONFIG_ARGON_NET_WIFI off, e.g. QEMU).  Within it the AP and
     * ESP-NOW entries are NULL unless their own build options are set. */
    const ag_wifi_api_t *wifi;

    /* ABI 0.41+: the DVP camera transport - NULL without
     * CONFIG_ARGON_ENABLE_CAMERA. */
    const ag_cam_api_t *cam;

    /* ABI 0.45+: raw flash stores.  Never NULL, but open() answers NULL on a
     * machine whose partition table declares no store. */
    const ag_store_api_t *store;

    /*
     * ABI 0.52+: threads of one program across the nodes.  Never NULL - a board
     * with no link answers "one node, this one" and runs every thread locally,
     * which is the same program working on one core count instead of two.  A
     * program written against this therefore runs unchanged on a single board,
     * and that is the point: the cluster is a size, not a different system.
     */
    const ag_clu_api_t *clu;

    /* ABI 0.55+: the board as a USB mass-storage device, on demand.  NULL
     * unless CONFIG_ARGON_USB_MSC (off by default) - probe with AG_HAS. */
    const ag_usbd_api_t *usbd;

    /* ABI 0.71+: the maths a signature needs, in the kernel rather than in
     * every image that checks one.  NULL unless CONFIG_ARGON_ENABLE_CRYPTO. */
    const ag_crypto_api_t *crypto AG_SINCE_71;

    /* ABI 0.80+: the board as a USB network card whose cable is its Wi-Fi.
     * NULL unless CONFIG_ARGON_USB_NET (off by default) - probe with AG_HAS. */
    const ag_usbnet_api_t *usbnet AG_SINCE_80;

    /* ABI 0.83+: raw samples from the radio's receiver.  NULL unless
     * CONFIG_ARGON_SDR (the original ESP32 only) - probe with AG_HAS. */
    const ag_sdr_api_t *sdr AG_SINCE_83;
} ag_api_t;
/* ------------------------------------------------------------------------ */
/* Executable image header                                                  */
/* ------------------------------------------------------------------------ */

#define AG_AXE_MAGIC 0x31455841u /* 'AXE1' little endian */

enum ag_axe_flags {
    AG_AXE_HOT_TEXT = 1u << 0,   /* .text must live in internal SRAM        */
    AG_AXE_NEEDS_GFX = 1u << 1,  /* refuses to start without a display      */
    AG_AXE_NEEDS_NET = 1u << 2,
    AG_AXE_DRIVER = 1u << 3,     /* .SYS module, entry is ag_driver_init    */
    AG_AXE_RESIDENT = 1u << 4,
    /*
     * Set by the build tool, not by the application: the two parts of the image
     * must be placed adjacent, data immediately after code, and share one bias.
     * Needed where code reaches its data PC-relatively - RISC-V does, with the
     * medany code model - so the distance between the parts cannot change.
     */
    AG_AXE_CONTIGUOUS = 1u << 5,
    AG_AXE_NEEDS_AUDIO = 1u << 6, /* refuses to start without api->audio    */
    /*
     * Run from flash (XIP) even when the code would fit the IRAM arena.
     *
     * The loader's default is to place code in the arena when it fits and fall
     * back to flash only when it does not - the arena is faster, so fitting is
     * the good case.  An application sets this to invert that on purpose: it
     * would rather leave the arena's internal SRAM free for something that
     * cannot come from flash.  The board this matters on has one radio and
     * sixty kilobytes of internal RAM: a Wi-Fi bring-up needs a ~36 KB
     * contiguous slice of it, and code the loader parked in the arena would
     * otherwise split the block the radio needs.  Sending that code to flash
     * instead keeps the internal RAM whole.
     *
     * Honoured only for a non-contiguous image (xtensa): flash cannot host a
     * contiguous image's data, so a contiguous one is placed in the arena
     * regardless.  On a part where the code will not fit the arena anyway (the
     * 8 KB arena on the original ESP32) the loader already chooses flash, and
     * the flag then only makes that choice intentional rather than incidental.
     */
    AG_AXE_WANT_XIP = 1u << 7,
    /*
     * Code from the PSRAM arena first, where this build has one.
     *
     * For a program that does not need internal SRAM's speed and does need it
     * left whole for something else: the shop, whose `store -web` brings up a
     * radio that wants one 30 KB block of internal RAM, measured short by
     * exactly the shop's own 32 KB of code on the S3-CAM (24 Oct 2026).  Not
     * flash (WANT_XIP): a run from flash costs a flash write and is slow.  When
     * the PSRAM arena cannot take it the usual order applies.  An older loader
     * ignores the bit and places the program as it always did.
     */
    AG_AXE_WANT_PSRAM = 1u << 9,
    /*
     * ABI 0.53: this program can be moved to another node while it runs.
     *
     * It is a PROMISE, not a permission, and the system will not move anything
     * that has not made it.  Migration in this system is consent rather than
     * transparency: there is no shared memory between boards, so a state that
     * was taken without the program's knowledge could not be put back
     * faithfully, and pretending otherwise would be the sort of lie that shows
     * up as a program that works until it doesn't.
     *
     * What the promise means, exactly:
     *   - the program checks proc->interrupted() often enough to notice;
     *   - when it notices and proc->migrate_wanted() is true, it packs what it
     *     needs into proc->migrate_save() and returns from ag_main;
     *   - at start-up it calls proc->migrate_restore(), and if there is
     *     something there it carries on from it instead of starting fresh;
     *   - and it REOPENS WHAT IT NEEDS itself.  A file, a device, a socket are
     *     different objects on the other board; nothing can move them, and the
     *     program that said it could migrate is the only thing that knows what
     *     it was holding and why.
     */
    AG_AXE_CAN_MIGRATE = 1u << 8,
    /*
     * Set by the build tool (mkaxe --fpu): this RISC-V image uses the
     * single-precision float unit and its calling convention (rv32imafc,
     * ilp32f).  Only the ESP32-P4 has one; the C3 and C6 do not, and an image
     * like this would load there and die on its first float instruction, so
     * their loader refuses it by name instead.  Without the flag an image is
     * rv32imc and runs on all three - floats then cost a software routine
     * each, which on the P4 made the valve model ten times slower than the
     * S3's (28 Oct 2026).  No call in this ABI takes or returns a float, so
     * an ilp32 image and an ilp32f kernel (the P4's) meet only at integers and
     * pointers, and both kinds of image run on the P4.
     */
    AG_AXE_NEEDS_FPU = 1u << 9,
    /*
     * ABI 0.72: a copy the shop made for one account (argon/licence.h).  Set
     * by the shop, never by a build: the code and data parts are XORed with a
     * keystream from that account's key, and the loader refuses the file on a
     * board without it.
     */
    AG_AXE_LICENSED = 1u << 10,
};

/*
 * Emitted by the SDK into every application image under the symbol
 * `__ag_app_header`.  The loader reads it before applying relocations.
 */
typedef struct {
    uint32_t magic;
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t flags;
    uint32_t stack_size;   /* 0 = kernel default                           */
    uint32_t heap_size;    /* 0 = kernel default                           */
    char     name[32];
    char     version[16];
    char     author[32];
    uint32_t reserved[8];  /* future: signature offset, resource offset     */
} ag_app_header_t;

/*
 * Every process gets this pointer installed before ag_main() is called.
 * Applications should use the inline wrappers in <argon/argon.h> instead of
 * touching it directly.
 */
extern const ag_api_t *g_ag_api;

static inline const ag_api_t *ag_api(void) { return g_ag_api; }

/* Application entry point, provided by the application. */
int ag_main(int argc, char **argv);

/* Driver module entry point, provided by .SYS modules. */
typedef ag_err_t (*ag_driver_init_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* ARGON_ABI_H */
