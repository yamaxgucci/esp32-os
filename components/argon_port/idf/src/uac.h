/*
 * ArgonOS port - what a USB sound card says about itself, and a rate changer.
 *
 * The two halves of usbaudio_hw.c that touch no hardware, kept apart so that
 * host-tests can run them (test_uac.c): the walk through a configuration
 * descriptor of USB Audio Class 1, and the filter that turns the rate a
 * program plays at into the one the card runs at.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_UAC_H
#define ARGON_PORT_UAC_H

#include <stdbool.h>
#include <stdint.h>

#define UAC_RATES 8

/* The playback stream chosen out of all a card offers. */
typedef struct {
    uint8_t  ac_itf;       /* the control interface: where volume lives       */
    uint8_t  itf, alt;     /* the streaming interface and its setting         */
    uint8_t  ep;           /* isochronous OUT                                 */
    uint8_t  fb_ep;        /* the card's own clock reported back, 0 = none    */
    uint8_t  fb_mps;
    uint8_t  interval;     /* bInterval of ep                                 */
    uint16_t mps;
    uint8_t  channels;     /* 1 or 2                                          */
    uint8_t  bytes;        /* of one sample: 2, 3 or 4                        */
    bool     rate_ctl;     /* the endpoint takes a rate                       */
    uint8_t  rates;        /* how many in rate[]; 0 = anything lo..hi         */
    uint32_t rate[UAC_RATES], rate_lo, rate_hi;
    uint8_t  fu;           /* the feature unit before the speaker, 0 = none   */
    uint8_t  fu_mute, fu_vol; /* bit 0 the master, bit n channel n            */
} uac_out_t;

typedef enum {
    UAC_NONE = 0,          /* no way to play here                             */
    UAC_OK,
    UAC_CLASS2,            /* it speaks only audio class 2 or later           */
} uac_found_t;

/* cfg: a whole configuration descriptor.  max_mps: the largest packet the
 * host can send; settings that need more are passed over. */
uac_found_t uac_find_out(const uint8_t *cfg, uint32_t len, uint16_t max_mps,
                         uac_out_t *out);

/* The card's rate to use for a program's; 0 if none fits the packet. */
uint32_t uac_pick_rate(const uac_out_t *o, uint32_t want);

/*
 * A rate changer: 32 points of a windowed sinc for every place between two
 * input samples that the ratio of the rates can land on.  Stereo, 16 bits.
 */
#define UAC_TAPS       32
#define UAC_PHASES_MAX 640

typedef struct {
    uint32_t in, out;      /* the two rates, divided by what they share       */
    uint32_t phases, at;   /* at: 0..out-1, where the next output lies        */
    int16_t *h;            /* phases x UAC_TAPS, the caller's memory          */
    int16_t  z[2][UAC_TAPS * 2]; /* what has come in, each side twice over    */
    uint32_t zi;
    uint32_t slow, slow_at; /* uac_src_slow */
    bool     fast;         /* the chip's vector unit does it, and does it right */
} uac_src_t;

/* samples of h[] that a pair of rates needs */
uint32_t uac_src_need(uint32_t in, uint32_t out);
void     uac_src_init(uac_src_t *s, uint32_t in, uint32_t out, int16_t *h);
/*
 * Two clocks.  A program keeps the board's time and the card its own; the card
 * the faster by 50 millionths eats 3 ms of what is in hand every minute, and a
 * reserve once spent is a gap again and again.  So the same sound is made to
 * last a little longer, by ppm millionths: the place of the output is held back
 * by the smallest step there is, 1/160 or 1/320 of a sample, now and then.
 * Nothing for rates whose step is coarse (24000 to 48000: half a sample).
 */
void     uac_src_slow(uac_src_t *s, uint32_t ppm);
/* How much, for so many frames in hand where `want` should be: up to 4000. */
static inline uint32_t uac_slow_for(uint32_t have, uint32_t want) { return have >= want ? 0u : (want - have) * 4000u / want; }
/* Takes up to *n_in frames and makes up to max_out; *n_in: how many it took. */
uint32_t uac_src_run(uac_src_t *s, const int16_t *in, uint32_t *n_in,
                     uint32_t in_channels, int16_t *out, uint32_t max_out);

#endif /* ARGON_PORT_UAC_H */
