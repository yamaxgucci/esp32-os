/*
 * ArgonOS - the framed link over a UART: how net/wlink's frames cross a
 * serial line.
 *
 * THE BYTES ARE THE WIRE'S, THE FRAMES ARE FOUND IN THEM.  A UART has no
 * transactions: it carries bytes, and a frame is wherever its header says
 * it is.  So the receiving task reads what the DMA has taken in, looks for
 * a header (0xA5 ? 0x5A), takes the frame's length from it, waits for the
 * rest, and checks the checksum over the whole frame.  Anything that is not
 * a frame - a byte lost to an overrun, a frame cut short, noise - costs a
 * one-byte step and a look for the next header; the stream's own offsets and
 * acknowledgements then have the lost frame sent again.
 *
 * A FRAME IS THE LENGTH IT IS.  The header and what it carries, no padding:
 * on SPI the transaction is the frame and its length is fixed, here an
 * acknowledgement is 24 bytes and not a frame's worth of zeros.  Both ends are
 * equal - there is no clock to hold - so each sends a frame when it has
 * something to say:
 *
 *   - data, and room for it at the other end;
 *   - a frame to send again, or a hole of its own to ask about;
 *   - an acknowledgement owed: UL_ACK_FRAMES frames' worth taken in since it
 *     last said, or UL_ACK_US since it took in any;
 *   - room made (its reader has taken as much since it last said, or has
 *     emptied the ring);
 *   - nothing for UL_KEEP_US - which is also how two ends that have not yet
 *     heard each other find out, at UL_HELLO_US.
 *
 * THE OTHER END'S ROOM IS EXACT HERE.  A frame carries both its sender's
 * acknowledgement and its room, reckoned at the same moment, so the other
 * end will take every byte up to ack + room and nothing past it: the
 * allowance is that edge less the next byte to send, with no guessing about
 * what was on its way.  (The SPI master has to guess, because the slave's
 * frames are built two transactions before they are clocked.)
 *
 * Two tasks, at the SPI link's priority: one receiving (it blocks in the
 * read), one sending (it blocks on the protocol's wake).
 *
 * BY DMA OR BY THE DRIVER, and the wire's configuration says which
 * (AG_UARTLINK_DMA).  By DMA (UHCI - the S3, the C3, the C6) two transmit
 * buffers go round: frames finish in the order they were given, so settling
 * the DMA to one out gives the older back; 16 Mbaud needs this.  By the
 * driver - every chip, the ESP32 that has no UHCI and the emulator that has
 * none either - a frame is copied into the driver's ring and read out of
 * its interrupt's, which at the cluster's 460 800 and 921 600 baud costs
 * nothing that matters.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/uartlink.h>

#include <string.h>

#include <argon/kernel.h>
#include <argon/log.h>

#include <argon/port/mem.h>
#include <argon/port/sync.h>
#include <argon/port/task.h>
#include <argon/port/time.h>
#include <argon/port/uart.h>
#include <argon/place.h>

#include "core/sysconfig.h"
#include "net/wtrace.h"
#include "net/wlink.h"

#define UL_PORTS     3
/* two: one on the wire while the next is built - queued behind it, so the
 * line does not go quiet between them */
#define UL_TXBUF     2u
/*
 * The send ring, in frames: what may be on the wire unacknowledged.  FOUR,
 * and three was measured, not guessed (Zero-C3, 16 Mbaud, 2 KB frames, 26 Sep
 * 2026): Z->C3 98.6% either way, but C3->Z fell from 98.7% to 92-96% - the
 * C3 waits for the Zero's acknowledgement with only three frames out.  One
 * frame is 2 KB a wire; six points of the wire are worth more.
 */
#define UL_TX_FRAMES 4u
/*
 * ...and never less than this many bytes (26 Sep 2026).  A message is now
 * taken whole or not at all, and bulk leaves room for a message of sound
 * behind it (AG_SPILINK_WHOLE, _YIELD): in the 4 KB ring of a 1 KB-frame
 * wire that left room for one 2 KB picture message at a time, and the wire
 * to the CYD fell from 748 KB/s to 422.  6 KB holds two and the sound.
 */
#define UL_TX_MIN_BYTES 6144u
/*
 * THE DEPTH IS IN THE LANES, BY TIME (2 Oct 2026).  A ring of 16 ms of a
 * 16 Mbaud wire kept it full while the S3's painter took a frame's snapshot
 * - 84% -> 91% - and the sound behind the picture in that one queue waited as
 * long: 83 periods dropped at the CYD in 40 s against 9.  So the stream stays
 * shallow and what may wait waits in its lane (wlink.c, by its budget): the
 * middle lane holds UL_LANE_MS of the wire, the others UL_LANE_SMALL each,
 * and only with UL_LANE_SPARE beside them - the CYD has not, and sends in
 * order as before.
 */
#define UL_LANE_MS    16u
#define UL_LANE_SMALL 4096u
#define UL_LANE_SPARE (64u * 1024u)
/* what one DMA read takes at most; the frame finder holds a frame and this */
#define UL_READ      1024u
#define UL_READ_MS   20u
/* the sending task looks at the world at least this often */
#define UL_TICK_MS   10u
#define UL_HELLO_US  20000
#define UL_KEEP_US   100000
/*
 * An acknowledgement alone goes when UL_ACK_FRAMES frames' worth have come in
 * since the last one said, or UL_ACK_US after any came in, whichever is
 * first; room made goes at the same UL_ACK_FRAMES frames.  The receive ring
 * holds three, so the sender never runs dry waiting.
 *
 * NOT FOR EVERY FRAME, TWICE OVER.  One 24-byte frame back for each one
 * received was ~1 800 a second from the C3, each a piece of its own in the
 * Zero's receive queue, and the queue threw some away.  And at 16 Mbaud every
 * frame a board SENDS while it receives costs it bits: on the Zero-C3 pair
 * the C3's receive lost single 1s between 0s (0xB5 read as 0xB1, the frame
 * the right length and wrong) - 150 to 180 frames in five seconds with an
 * answer for each frame or half-frame of room, 45 with one for every two,
 * none at 8 or 10 Mbaud, none with the C3 silent.  92% of the wire became 97%
 * (25 Sep 2026).
 */
/*
 * THE RECEIVER'S ROOM, IN FRAMES: what the other end may send ahead of what
 * this one has read (1 Oct 2026).  Three was a window of 3 KB at 1 KB frames
 * - two milliseconds of a 16 Mbaud wire - and the S3 painting on the CYD sat
 * in its send for 346 us of every 640-byte message, the wire 70% used at any
 * window of its own; with 2 KB frames, room for twice as much, 77%.
 */
#define UL_RX_FRAMES 3u
/* ...doubled, both of them, for frames under 2 KB: a 2 KB frame carries the
 * window it needs already, and the C3 has no memory for more of them */
#define UL_SMALL_FRAME 2048u
#define UL_ACK_FRAMES 2u
#define UL_ACK_US    2000
/*
 * Fewer reports make a lost one dearer: a sender its last report held back
 * sends nothing more, so nothing tells the receiver its answer went missing
 * - and the C3's receive turns bits in the Zero's acknowledgements too (27
 * to 72 in five seconds of C3->Z).  So a receiver the line has gone quiet on
 * says it again, UL_ACK_US apart, this many times.
 */
#define UL_RETELLS   3u
#define UL_PRIO      9u
#define UL_STACK     3072u
#define UL_STOP_MS   500u

typedef struct {
    wlink_t w;
    int     port;
    bool    dma; /* by the UART's DMA, or through its driver */
    /* and what goes out: by DMA where the port has one to send with - the
     * ESP32 receives by its UHCI and sends through the driver (29 Sep 2026) */
    bool    dma_tx;
    /* two allocations: the transmit buffers, which the DMA reads and so must
     * be in memory it can reach, and the frame finder's buffer with the two
     * rings, which can be anywhere - on the Zero, PSRAM; as one 42 KB piece
     * of internal memory it did not fit beside the port's receive rings */
    uint8_t *dmem;
    uint8_t *mem;
    uint8_t *lmem; /* the lanes of blocks waiting to go (wlink_t.lane) */
    uint8_t *txf[UL_TXBUF];
    unsigned txk;
    uint8_t *pbuf;
    uint32_t pcap;
    uint32_t have;

    /* what the last frame out said, so the next is sent only when there is
     * something new to say */
    uint32_t ack_sent;
    uint32_t space_sent;
    int64_t  last_tx;
    /* when the other last sent anything new, and the reports since */
    uint32_t rx_seen;
    int64_t  rx_seen_at;
    uint32_t retells;

    volatile bool  stop;
    ag_port_task_t rx_task;
    ag_port_task_t tx_task;
    ag_port_sem_t  exit_sem;

    uint32_t frames_tx;
    uint32_t frames_rx;
    uint32_t skipped;

    /*
     * What a damaged frame WAS, told by where the next good one began: nearer
     * than its length said - bytes fell out of the line; exactly its length -
     * the bytes are all there and some are wrong.  `abs` counts every byte
     * the parse buffer has let go of, so a place in it is a place in the line.
     */
    uint32_t abs;
    uint32_t bad_at;
    uint32_t bad_len;
    bool     bad_open;
    uint32_t dmg_short;   /* frames bytes fell out of */
    uint32_t dmg_missing; /* ... and how many bytes, all told */
    uint32_t dmg_inplace; /* frames the right length and wrong */
    uint32_t errors;
    ag_err_t last_error;
} uartlink_t;

/*
 * On the heap, made by the first open of a port and kept (the lock and the
 * wakes in it have to outlive a close), and not three of them in the
 * kernel's statics: a few hundred bytes each, and the S3's emulator build
 * then overflowed its DRAM by 2 816 - for ports most boards never open.
 */
static uartlink_t *s_ul[UL_PORTS];

static void lock(uartlink_t *u) { (void)ag_port_mutex_take(u->w.lock, AG_PORT_FOREVER); }

static void unlock(uartlink_t *u) { (void)ag_port_mutex_give(u->w.lock); }

static ag_port_ticks_t ticks_at_least(uint32_t ms)
{
    const ag_port_ticks_t t = ag_port_ms_to_ticks(ms);
    return (t == 0u) ? 1u : t;
}

static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

static uint32_t get32(const uint8_t *p) { return get16(p) | (get16(p + 2) << 16); }

static void note_error(uartlink_t *u, ag_err_t e)
{
    lock(u);
    if (u->errors == 0u) {
        u->last_error = e;
    }
    u->errors++;
    unlock(u);
}

static uartlink_t *ul_of(int port)
{
    return (port >= 0 && port < UL_PORTS) ? s_ul[port] : NULL;
}

static uartlink_t *ul_make(int port)
{
    if (port < 0 || port >= UL_PORTS) {
        return NULL;
    }
    if (s_ul[port] == NULL) {
        uartlink_t *u = ag_port_alloc(sizeof(*u), AG_MEM_FAST | AG_MEM_BYTE);
        if (u == NULL) {
            u = ag_port_alloc(sizeof(*u), AG_MEM_BYTE);
        }
        if (u != NULL) {
            memset(u, 0, sizeof(*u));
        }
        s_ul[port] = u;
    }
    return s_ul[port];
}

/* Out of range, or a port no link was ever opened on. */
static ag_err_t ul_absent(int port)
{
    return (port >= 0 && port < UL_PORTS) ? -AG_ENODEV : -AG_ERANGE;
}

/* ---------------------------------------------------------------------- */
/* Receiving: frames found in the bytes                                   */
/* ---------------------------------------------------------------------- */

static void find_frames(uartlink_t *u)
{
    uint32_t at = 0;
    bool     any = false;
    for (;;) {
        const uint32_t left = u->have - at;
        if (left < WL_HDR) {
            break;
        }
        const uint8_t *f = u->pbuf + at;
        if (f[0] != 0xA5u || f[2] != 0x5Au) {
            at++;
            u->skipped++;
            continue;
        }
        /* to the front: the checksum reads words, and so the frame has to
         * start on one */
        if (at != 0u) {
            memmove(u->pbuf, f, left);
            u->have = left;
            u->abs += at;
            at = 0;
            f = u->pbuf;
        }
        const uint32_t len = wl_frame_len(f, left);
        if (len == 0u) {
            break; /* not all of the header yet */
        }
        if (len == UINT32_MAX || len > u->w.block) {
            at = 1;
            u->skipped++;
            continue;
        }
        if (left < len) {
            break; /* the rest of the frame is still coming */
        }
        if (wl_sum(f, len - WL_HDR) != get32(f + 20)) {
            /* not a frame after all, or a damaged one: a step, and look
             * again - its length may be as wrong as the rest of it */
            if (!u->bad_open) {
                u->bad_open = true;
                u->bad_at = u->abs;
                u->bad_len = len;
            }
            at = 1;
            u->skipped++;
            continue;
        }
        if (u->bad_open) {
            const uint32_t dist = u->abs - u->bad_at;
            if (dist < u->bad_len) {
                u->dmg_short++;
                u->dmg_missing += u->bad_len - dist;
            } else if (dist == u->bad_len) {
                u->dmg_inplace++;
            }
            u->bad_open = false;
        }
        (void)wl_rx(&u->w, f, len);
        u->frames_rx++;
        any = true;
        at = len;
    }
    if (at > 0u) {
        memmove(u->pbuf, u->pbuf + at, u->have - at);
        u->have -= at;
        u->abs += at;
    }
    if (any) {
        /* an acknowledgement is owed now, and maybe a frame sent again */
        (void)ag_port_sem_give(u->w.tx_sem);
    }
}

/* What has arrived, up to UL_READ, waiting UL_READ_MS for the first byte. */
static int32_t take_in(uartlink_t *u)
{
    uint8_t *const at = u->pbuf + u->have;
    if (u->dma) {
        return ag_port_uart_dma_read(u->port, at, UL_READ, UL_READ_MS);
    }
    /* the driver's read waits for ALL it is asked for: so what is there,
     * or one byte with the wait */
    const int32_t there = ag_port_uart_pending(u->port);
    if (there > 0) {
        return ag_port_uart_read(u->port, at,
                                 ((uint32_t)there < UL_READ) ? (uint32_t)there
                                                             : UL_READ,
                                 0u);
    }
    return ag_port_uart_read(u->port, at, 1u, UL_READ_MS);
}

/* A frame out.  By DMA the buffer is the hardware's until it is settled
 * back; through the driver it is copied and the caller's again at once. */
static int32_t put_out(uartlink_t *u, const uint8_t *f, uint32_t len)
{
    if (u->dma_tx) {
        return ag_port_uart_dma_submit(u->port, f, len);
    }
    uint32_t done = 0;
    while (done < len) {
        const int32_t n = ag_port_uart_write(u->port, f + done, len - done);
        if (n < 0) {
            return n;
        }
        if (n == 0) {
            ag_port_task_delay(1);
        }
        done += (uint32_t)n;
    }
    return (int32_t)len;
}

static void rx_task(void *arg)
{
    uartlink_t *u = (uartlink_t *)arg;
    while (!u->stop) {
        const int32_t n = take_in(u);
        if (n <= 0) {
            continue;
        }
        u->have += (uint32_t)n;
        find_frames(u);
    }
    (void)ag_port_sem_give(u->exit_sem);
    ag_port_task_delete(NULL);
}

/* ---------------------------------------------------------------------- */
/* Sending: a frame whenever there is something new to say                */
/* ---------------------------------------------------------------------- */

static void tx_task(void *arg)
{
    uartlink_t *u = (uartlink_t *)arg;
    wlink_t    *w = &u->w;
    uint32_t    wait_ms = UL_TICK_MS;
    while (!u->stop) {
        (void)ag_port_sem_take(w->tx_sem, ticks_at_least(wait_ms));
        while (!u->stop) {
            wl_rto_check(w);
            (void)wl_feed(w); /* the lanes into the stream, what fits */
            const int64_t now = ag_port_us();
            lock(u);
            uint32_t allow = 0;
            if (w->agreed && w->peer_known) {
                const uint32_t edge = w->peer_ack + w->peer_room;
                const uint32_t next = w->tx_base + w->sent_off;
                if ((int32_t)(edge - next) > 0) {
                    allow = edge - next;
                }
            }
            const bool data = w->tx.count > w->sent_off && allow > 0u &&
                              w->infl_n < WL_WIN;
            const bool again = w->resend || w->nak_pending;
            const uint32_t pay = w->frame - WL_HDR;
            const uint32_t unacked = w->rx_next - u->ack_sent;
            wt_note(WT_TXWAKE, unacked);
            const bool     ack = unacked >= UL_ACK_FRAMES * pay ||
                             (unacked > 0u && now - u->last_tx >= UL_ACK_US);
            const uint32_t space = ring_space(&w->rx);
            /* room: what the sender may still send on the last report, and
             * what a report now would add to it - told when that is
             * UL_ACK_FRAMES frames, or half of one to a sender short of a
             * frame */
            const uint32_t left =
                (u->space_sent > unacked) ? u->space_sent - unacked : 0u;
            const uint32_t gain = (space > left) ? space - left : 0u;
            const bool     roomy = gain >= UL_ACK_FRAMES * pay ||
                               (left < pay && gain >= pay / 2u);
            if (w->rx_next != u->rx_seen) {
                u->rx_seen = w->rx_next;
                u->rx_seen_at = now;
                u->retells = 0;
            }
            /* the last report lost?  A sender it held back says nothing
             * more, so it is told again - a few times, then left to the
             * keep-alive */
            const bool retell = w->peer_known && u->retells < UL_RETELLS &&
                                space >= pay &&
                                now - u->rx_seen_at >= UL_ACK_US &&
                                now - u->last_tx >= UL_ACK_US;
            wait_ms = (unacked > 0u || (w->peer_known &&
                                        u->retells < UL_RETELLS))
                          ? (uint32_t)(UL_ACK_US / 1000)
                          : UL_TICK_MS;
            unlock(u);
            const bool quiet = (now - u->last_tx) >=
                               (w->peer_known ? UL_KEEP_US : UL_HELLO_US);
            if (!data && !again && !ack && !roomy && !retell && !quiet) {
                /* for the trace: the leave it had, and what was unsent */
                wt_note(WT_NOTHING,
                        (allow & 0xFFFFu) |
                            ((w->tx.count - w->sent_off) << 16));
                if (w->tx.count <= w->sent_off) {
                    w->pr_stop_empty++;
                } else if (allow == 0u) {
                    w->pr_stop_credit++;
                } else {
                    w->pr_stop_win++;
                }
                break;
            }
            /* the older transmit buffer back: the other may still be on
             * the wire */
            if (u->dma_tx) {
                const int64_t  s0 = ag_port_us();
                const ag_err_t e =
                    ag_port_uart_dma_settle(u->port, UL_TXBUF - 1u);
                w->pr_settles++;
                w->pr_settle_us += ag_port_us() - s0;
                wt_note(WT_SETTLED, 0u);
                if (e != AG_OK) {
                    note_error(u, e);
                    break;
                }
            }
            uint8_t *const f = u->txf[u->txk];
            bool           nak_was = false;
            uint32_t       wire = 0;
            const uint32_t n = wl_build(w, f, allow, 0u, &nak_was, &wire);
            wt_note(WT_BUILT, n);
            const int32_t  rc = put_out(u, f, wire);
            if (rc < 0) {
                wl_unbuild(w, n, nak_was);
                note_error(u, (ag_err_t)rc);
                ag_port_task_delay(1);
                break;
            }
            u->ack_sent = get32(f + 8);
            u->space_sent = space;
            u->last_tx = now;
            if (retell) {
                u->retells++;
            }
            u->txk = u->dma_tx ? (u->txk + 1u) % UL_TXBUF : 0u;
            u->frames_tx++;
            w->pr_wire_bytes += wire;
            if (u->dma_tx) {
                const uint32_t q = ag_port_uart_dma_last_quiet(u->port);
                if (q != 0u) {
                    wt_note(WT_QUIET, q);
                }
            }
            wt_note(WT_SUBMIT, wire);
        }
    }
    if (u->dma_tx) {
        (void)ag_port_uart_dma_drain(u->port);
    }
    (void)ag_port_sem_give(u->exit_sem);
    ag_port_task_delete(NULL);
}

/* ---------------------------------------------------------------------- */
/* Open and close                                                          */
/* ---------------------------------------------------------------------- */

uint32_t ag_uartlink_frame(uint32_t frame)
{
    if (frame == 0u) {
        /* the board's own: how much memory a link may cost is its business */
        const int32_t v =
            ag_cfg_get_int(ag_sysconfig(), "wire.frame", (int32_t)4096);
        frame = (v > 0) ? (uint32_t)v : 4096u;
    }
    return (frame > WL_FRAME_MAX) ? WL_FRAME_MAX : frame;
}

ag_err_t ag_uartlink_open(int port, uint32_t baud, uint32_t frame,
                          uint32_t flags)
{
    if (port < 0 || port >= UL_PORTS) {
        return -AG_ERANGE;
    }
    uartlink_t *const u = ul_make(port);
    if (u == NULL) {
        return -AG_ENOMEM;
    }
    wlink_t *const w = &u->w;
    if (w->lock == NULL) {
        w->lock = ag_port_mutex_new();
    }
    if (w->rx_sem == NULL) {
        w->rx_sem = ag_port_sem_new_counting(255u, 0u);
    }
    if (w->space_sem == NULL) {
        w->space_sem = ag_port_sem_new_binary();
    }
    if (w->tx_sem == NULL) {
        w->tx_sem = ag_port_sem_new_binary();
    }
    if (u->exit_sem == NULL) {
        u->exit_sem = ag_port_sem_new_counting(2u, 0u);
    }
    if (w->lock == NULL || w->rx_sem == NULL || w->space_sem == NULL ||
        w->tx_sem == NULL || u->exit_sem == NULL) {
        return -AG_ENOMEM;
    }
    frame = ag_uartlink_frame(frame);
    if (frame < WL_HELLO || frame % WL_UNIT != 0u) {
        return -AG_EINVAL;
    }

    /* the port's receive rings first, which it keeps: allocated after this
     * link's memory they sat in the middle of its hole when it was freed,
     * and the next open on a C3 found no 21 KB in one piece */
    /*
     * Each way by DMA where the chip does it without loss (1 Oct 2026): the
     * receive only by the ring that is never stopped, and where there is
     * none - the S3 - through the driver, while it still sends by DMA.  The
     * S3's own DMA receive lost whole frames; a board's `dma = no` written
     * for that turned its sending off too, and the S3 then spent 234 us of
     * its processor on every frame it sent through the driver.
     */
    const bool want = (flags & AG_UARTLINK_DMA) != 0u;
    const bool dma = want && ag_port_uart_dma_can_receive();
    if (dma) {
        /* what the other end may have in flight is our room, three
         * frames: four, and the reader's moment on top */
        const ag_err_t le = ag_port_uart_dma_listen_ring(port, 4u * frame);
        if (le != AG_OK) {
            return le;
        }
    }

    lock(u);
    if (w->open) {
        unlock(u);
        return -AG_EBUSY;
    }
    const uint32_t pay = frame - WL_HDR;
    /*
     * UL_TX_FRAMES frames of what is sent and not yet acknowledged - twice
     * that under 2 KB a frame (1 Oct 2026, S3 -> CYD picture at 16 Mbaud,
     * 1 KB frames): 69.6% of the wire -> 77.2%.  The rule is small frames and
     * more of them, never bigger frames; x4 gave 78.2% and left the CYD 6 KB.
     */
    const uint32_t more = (frame < UL_SMALL_FRAME) ? 2u : 1u;
    /* the receive room doubled, not the send ring (2 Oct 2026): what may be
     * on the way is the far end's room, and what waits to go waits in the
     * lanes now - eight frames to send cost the CYD, which sends answers of
     * thirty bytes, 2 KB it had not got */
    w->txcap = (UL_TX_FRAMES * pay < UL_TX_MIN_BYTES)
                   ? UL_TX_MIN_BYTES
                   : ((UL_TX_FRAMES * pay + 3u) & ~3u);
    w->rxcap = (UL_RX_FRAMES * more * pay + 3u) & ~3u;
    u->pcap = frame + UL_READ;
    /* lanes only with memory to spare beside them (UL_LANE_SPARE), and then
     * a send ring that holds all the far end's room - which is this end's,
     * the same rule both ways - a frame not yet sent, and the room left for a
     * block that goes at once */
    const uint32_t lane_deep =
        (uint32_t)(((uint64_t)baud / 10u * UL_LANE_MS / 1000u + 3u) & ~3u);
    const uint32_t lane_bytes = UL_LANE_SMALL + lane_deep + UL_LANE_SMALL;
    /*
     * IN SLOW MEMORY, OR NOT AT ALL (2 Oct 2026).  Counted against all the
     * memory there is, the CYD - no PSRAM, and at start-up still most of its
     * 270 KB free - took 34 KB of lanes and a larger send ring for a link on
     * which it sends acknowledgements, and then had 1 KB left: no task to
     * attach its neighbour's devices, no 4 KB worker for a request.  A board
     * without slow memory sends as it did before the lanes.
     */
    const bool     plenty =
        ag_port_mem_free(AG_MEM_SLOW) >= lane_bytes + UL_LANE_SPARE;
    if (plenty && w->txcap < w->rxcap + pay + 1280u) {
        w->txcap = (w->rxcap + pay + 1280u + 3u) & ~3u;
    }
    const bool   dma_tx = want && ag_port_uart_dma_can_send() &&
                        ag_port_uart_dma_ready(port);
    const size_t dbytes = (size_t)(dma_tx ? UL_TXBUF : 1u) * frame;
    const size_t bytes = (size_t)u->pcap + w->txcap + w->rxcap;
    /*
     * THE TRANSMIT BUFFERS IN INTERNAL MEMORY (1 Oct 2026).  "Reachable by
     * DMA" includes the S3's PSRAM, and there the DMA shares the external
     * bus with every program drawing in PSRAM: a 1 KB frame took 2.5 ms
     * instead of 0.64 to go out while the painter copied a frame, and the
     * wire stood still behind it.  PSRAM only if there is nothing else.
     */
    u->dmem = ag_port_alloc_aligned(4u, dbytes, AG_MEM_DMA | AG_MEM_FAST);
    if (u->dmem == NULL) {
        u->dmem = ag_port_alloc_aligned(4u, dbytes, AG_MEM_DMA);
    }
    if (u->dmem != NULL) {
        ag_log(AG_LOG_INFO, "uartlink", "uart%d: %u B of transmit buffers at %p",
               port, (unsigned)dbytes, (void *)u->dmem);
    }
    /* the rings are the processor's, never the DMA's: with memory to spare
     * (and so the larger send ring) in the slow memory where there is one -
     * in internal memory the larger ring left the emulated S3 2.5 KB short
     * of a program's thread stacks (nodetest, 2 Oct 2026) */
    u->mem = NULL;
    if (u->dmem != NULL && plenty) {
        u->mem = ag_port_alloc(bytes, AG_MEM_SLOW | AG_MEM_BYTE);
    }
    if (u->dmem != NULL && u->mem == NULL) {
        u->mem = ag_port_alloc(bytes, AG_MEM_BYTE);
    }
    uint32_t lanes[WL_LANES] = {0u, 0u, 0u};
    {
        const uint32_t deep = lane_deep;
        const uint32_t want = lane_bytes;
        if (u->mem != NULL && u->lmem == NULL && plenty) {
            /* in the slow memory where there is one: the S3's internal
             * memory is the game's and the radio's */
            u->lmem = ag_port_alloc(want, AG_MEM_SLOW | AG_MEM_BYTE);
            if (u->lmem == NULL) {
                u->lmem = ag_port_alloc(want, AG_MEM_BYTE);
            }
        }
        if (u->lmem != NULL) {
            lanes[0] = UL_LANE_SMALL;
            lanes[1] = deep;
            lanes[2] = UL_LANE_SMALL;
        }
    }
    if (u->mem != NULL) {
        ag_log(AG_LOG_INFO, "uartlink",
               "uart%d: rings at %p, %u B to send, %u B to receive; lanes "
               "%u/%u/%u B (%u ms of the wire in the middle one)",
               port, (void *)u->mem, (unsigned)w->txcap, (unsigned)w->rxcap,
               (unsigned)lanes[0], (unsigned)lanes[1], (unsigned)lanes[2],
               (unsigned)(baud >= 10u ? (uint64_t)lanes[1] * 10000u / baud
                                      : 0u));
    }
    if (u->mem == NULL) {
        ag_port_free(u->dmem);
        u->dmem = NULL;
        unlock(u);
        ag_log(AG_LOG_WARN, "uartlink",
               "uart%d: no %u + %u bytes for the link", port,
               (unsigned)dbytes, (unsigned)bytes);
        return -AG_ENOMEM;
    }
    for (unsigned k = 0; k < UL_TXBUF; k++) {
        u->txf[k] = u->dmem + (dma_tx ? (size_t)k * frame : 0u);
    }
    uint8_t *p = u->mem;
    u->pbuf = p;
    p += u->pcap;
    w->tx = (ring_t){.mem = p, .cap = w->txcap};
    p += w->txcap;
    w->rx = (ring_t){.mem = p, .cap = w->rxcap};
    wl_lanes(w, u->lmem, lanes);

    w->framed = true;
    w->master = false;
    /* equal ends: no roles to check, the frame agreed on the first header
     * heard, and the sending task woken by writers and by readers alike */
    w->role_check = false;
    w->agree_by_len = false;
    w->kick_writes = true;
    w->kick_reads = true;
    wl_reset(w, frame, flags);
    u->port = port;
    u->dma = dma;
    u->dma_tx = dma_tx;
    u->txk = 0;
    u->have = 0;
    u->ack_sent = 0;
    u->space_sent = 0;
    u->last_tx = 0;
    u->stop = false;
    u->frames_tx = 0;
    u->frames_rx = 0;
    u->skipped = 0;
    u->rx_seen = 0;
    u->rx_seen_at = 0;
    u->retells = 0;
    u->abs = 0;
    u->bad_open = false;
    u->dmg_short = 0;
    u->dmg_missing = 0;
    u->dmg_inplace = 0;
    u->errors = 0;
    u->last_error = AG_OK;
    w->open = true;
    unlock(u);

    /*
     * THE WIRE'S TWO TASKS LIVE ON THE SYSTEM CORE.
     *
     * They used to be pinned to the APPLICATION core, which is the one core
     * on this machine that is promised to something else - and they run at
     * UL_PRIO, five steps above an application, so every frame in either
     * direction preempts whatever the application was doing, instantly.
     *
     * Measured on the pedal, 11 Nov 2026, with `cpu` while a panel was being
     * drawn on the neighbour's glass:
     *
     *   core 0: 98.7% IDLE0,  1.1% stomp.paint   (the drawing: nearly free)
     *   core 1: 58.4% STOMP,  0.6% uartlink, 0.5% uartltx
     *
     * That one per cent is not the cost; the interruption is.  The amplifier
     * owes the codec a block every 2902 us and the two tasks above cut into
     * whichever stage was running - the click log shows the valves or the
     * cabinet at twice their average in every late block, never both, which
     * is what being stopped mid-stage looks like.  The same amplifier with
     * `noscreen`, nothing else changed, went sixty seconds with not one late
     * block; with the picture it lost one to three a second, and Maxim heard
     * every one of them as crackle.
     *
     * The console task has said this since it was written: "the application
     * core is meant to stay free for the application".  A wire is the
     * kernel's work, not the program's.
     */
    const int core = 0;
    /* [memory] link.tasks: internal first by default - these two carry the
     * wire's every frame.
     *
     * [stacks] link: the same two are mostly waiting, and `mem /t` on a CYD
     * showed four kilobytes of eleven hundred used between them.  The default
     * does not change; a board that wants the memory back says so in its
     * configuration, and changing it is a reboot rather than a rebuild. */
    const size_t link_stack =
        ag_cfg_bytes(ag_sysconfig(), "stacks.link", UL_STACK);
    const bool ok_rx = ag_place_task("link.tasks", rx_task, "uartlink",
                                     link_stack, u, UL_PRIO, core,
                                     (void **)&u->rx_task, NULL);
    const bool ok_tx = ok_rx && ag_place_task("link.tasks", tx_task, "uartltx",
                                              link_stack, u, UL_PRIO, core,
                                              (void **)&u->tx_task, NULL);
    if (!ok_tx) {
        u->stop = true;
        if (ok_rx) {
            (void)ag_port_sem_take(u->exit_sem, ticks_at_least(UL_STOP_MS));
        }
        lock(u);
        w->open = false;
        ag_port_free(u->mem);
        ag_port_free(u->dmem);
        u->mem = NULL;
        u->dmem = NULL;
        unlock(u);
        return -AG_ENOMEM;
    }
    return AG_OK;
}

ag_err_t ag_uartlink_probe(int port, ag_uartlink_probe_t *out)
{
    uartlink_t *const u = ul_of(port);
    if (u == NULL || out == NULL || u->w.lock == NULL) {
        return -AG_ENODEV;
    }
    static int64_t s_at[UL_PORTS];
    static uint32_t s_frames[UL_PORTS], s_rx[UL_PORTS], s_subs[UL_PORTS];
    wlink_t *const w = &u->w;
    const int64_t  now = ag_port_us();
    lock(u);
    out->sends = w->pr_sends;
    out->space_waits = w->pr_space_waits;
    out->send_us = (uint32_t)w->pr_send_us;
    out->space_us = (uint32_t)w->pr_space_us;
    out->stop_empty = w->pr_stop_empty;
    out->stop_credit = w->pr_stop_credit;
    out->stop_win = w->pr_stop_win;
    out->settles = w->pr_settles;
    out->settle_us = (uint32_t)w->pr_settle_us;
    out->wire_bytes = (uint32_t)w->pr_wire_bytes;
    out->frames = u->frames_tx - s_frames[port];
    out->frames_rx = u->frames_rx - s_rx[port];
    out->elapsed_us = (s_at[port] != 0) ? (uint32_t)(now - s_at[port]) : 0u;
    uint32_t subs = 0;
    ag_port_uart_dma_tx_gaps(port, &subs, &out->dma_idle, &out->dma_idle_us);
    out->dma_subs = subs - s_subs[port];
    s_subs[port] = subs;
    w->pr_sends = w->pr_space_waits = 0;
    w->pr_send_us = w->pr_space_us = 0;
    w->pr_stop_empty = w->pr_stop_credit = w->pr_stop_win = 0;
    w->pr_settles = 0;
    w->pr_settle_us = 0;
    w->pr_wire_bytes = 0;
    out->acked = w->pr_acked;
    out->rtt_avg_us = w->pr_acked ? (uint32_t)(w->pr_rtt_us / w->pr_acked) : 0u;
    out->rtt_max_us = w->pr_rtt_max_us;
    out->room_avg =
        w->pr_room_n ? (uint32_t)(w->pr_room_sum / w->pr_room_n) : 0u;
    out->room_min = w->pr_room_min;
    out->rxcap_peer = w->txcap;
    out->small_ooo = w->pr_small_ooo;
    out->small_hole = w->pr_small_hole;
    out->small_full = w->pr_small_full;
    w->pr_small_ooo = w->pr_small_hole = w->pr_small_full = 0;
    for (unsigned k = 0; k < 3u; k++) {
        out->lane_fed[k] = w->pr_lane_fed[k];
        out->lane_late[k] = w->pr_lane_late[k];
        out->lane_late_ms[k] = w->pr_lane_late_ms[k];
        out->lane_waits[k] = w->pr_lane_waits[k];
        w->pr_lane_fed[k] = w->pr_lane_late[k] = 0;
        w->pr_lane_late_ms[k] = w->pr_lane_waits[k] = 0;
    }
    out->lane_blocked = w->pr_lane_blocked;
    w->pr_lane_blocked = 0;
    w->pr_acked = w->pr_rtt_max_us = w->pr_room_n = w->pr_room_min = 0;
    w->pr_rtt_us = 0;
    w->pr_room_sum = 0;
    s_frames[port] = u->frames_tx;
    s_rx[port] = u->frames_rx;
    s_at[port] = now;
    unlock(u);
    return AG_OK;
}

ag_err_t ag_uartlink_stats(int port, ag_spilink_stats_t *out)
{
    uartlink_t *const u = ul_of(port);
    if (u == NULL) {
        return ul_absent(port);
    }
    if (out == NULL) {
        return -AG_EINVAL;
    }
    if (u->w.lock == NULL) {
        return -AG_ENODEV;
    }
    memset(out, 0, sizeof(*out));
    lock(u);
    wl_stats(&u->w, out);
    out->blocks_clocked = u->frames_tx;
    out->blocks_data = u->frames_rx;
    out->timeouts = u->skipped;
    out->stalls = ag_port_uart_dma_overruns(u->port);
    out->short_frames = u->dmg_short;
    out->wire_us = u->dmg_missing;
    out->blocks_unarmed = u->dmg_inplace;
    out->errors = u->errors;
    out->last_error = u->last_error;
    unlock(u);
    return AG_OK;
}

ag_err_t ag_uartlink_close(int port, ag_spilink_stats_t *out)
{
    uartlink_t *const u = ul_of(port);
    if (u == NULL) {
        return ul_absent(port);
    }
    if (u->w.lock == NULL || !u->w.open) {
        return -AG_ENODEV;
    }
    if (out != NULL) {
        (void)ag_uartlink_stats(port, out);
    }
    u->stop = true;
    (void)ag_port_sem_give(u->w.tx_sem);
    const bool rx_gone =
        ag_port_sem_take(u->exit_sem, ticks_at_least(UL_STOP_MS));
    const bool tx_gone =
        ag_port_sem_take(u->exit_sem, ticks_at_least(UL_STOP_MS));
    lock(u);
    u->w.open = false;
    unlock(u);
    /* a reader or a writer waiting sees the link closed when it wakes */
    wl_rx_wake(&u->w);
    (void)ag_port_sem_give(u->w.space_sem);
    if (!rx_gone || !tx_gone) {
        /* a task still inside the port: its buffers are not ours to free */
        ag_log(AG_LOG_WARN, "uartlink", "uart%d: a link task did not stop",
               port);
        return -AG_ETIMEDOUT;
    }
    lock(u);
    ag_port_free(u->mem);
    ag_port_free(u->dmem);
    ag_port_free(u->lmem);
    u->mem = NULL;
    u->dmem = NULL;
    u->lmem = NULL;
    {
        const uint32_t none[WL_LANES] = {0u, 0u, 0u};
        wl_lanes(&u->w, NULL, none);
    }
    memset(&u->w.tx, 0, sizeof(u->w.tx));
    memset(&u->w.rx, 0, sizeof(u->w.rx));
    unlock(u);
    return AG_OK;
}

/* ---------------------------------------------------------------------- */
/* The reader's and the writer's calls: the protocol's                    */
/* ---------------------------------------------------------------------- */

static wlink_t *wl_of(int port)
{
    uartlink_t *const u = ul_of(port);
    return (u == NULL) ? NULL : &u->w;
}

int32_t ag_uartlink_write(int port, const void *buf, size_t len)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL : wlink_write(w, buf, len);
}

int32_t ag_uartlink_write_wait(int port, const void *buf, size_t len,
                               uint32_t timeout_ms)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL : wl_write_wait(w, buf, len, timeout_ms);
}

int32_t ag_uartlink_send(int port, const void *buf, size_t len, uint32_t flags,
                         uint32_t timeout_ms)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL : wl_send(w, buf, len, flags, timeout_ms);
}

int32_t ag_uartlink_recv(int port, void *buf, size_t cap,
                         ag_spilink_block_t *info, uint32_t timeout_ms)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL : wl_recv(w, buf, cap, info, timeout_ms);
}

int32_t ag_uartlink_send2(int port, const void *head, size_t hlen,
                       const void *buf, size_t len, uint32_t flags,
                       uint32_t timeout_ms)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL
                       : wl_send2(w, head, hlen, buf, len, flags, timeout_ms);
}

int32_t ag_uartlink_recv2(int port, void *head, size_t hcap, void *buf,
                       size_t cap, ag_spilink_block_t *info,
                       uint32_t timeout_ms)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL
                       : wl_recv2(w, head, hcap, buf, cap, info, timeout_ms);
}

int32_t ag_uartlink_read(int port, void *buf, size_t len, uint32_t timeout_ms)
{
    wlink_t *const w = wl_of(port);
    return (w == NULL) ? -AG_EINVAL : wlink_read(w, buf, len, timeout_ms);
}
