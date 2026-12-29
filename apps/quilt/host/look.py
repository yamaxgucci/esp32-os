#!/usr/bin/env python3
"""Numbers of a WAV that render.c made: loudness, peaks, steps that click, DC.

    look.py FILE.WAV [seconds a line]
Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""
import sys
import wave
import numpy as np

w = wave.open(sys.argv[1])
r = w.getframerate()
x = np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, w.getnchannels()) / 32768
db = lambda v: 20 * np.log10(v + 1e-9)
each = float(sys.argv[2]) if len(sys.argv) > 2 else len(x) / r
f = np.fft.rfftfreq(8192, 1 / r)
for a in np.arange(0, len(x) / r - .01, each):
    y = x[int(a * r):int((a + each) * r)]
    m = y.mean(1)
    n = max(1, len(m) // 8192)
    s = sum(np.abs(np.fft.rfft(m[i * 8192:(i + 1) * 8192] * np.hanning(8192), 8192)) ** 2 for i in range(n) if len(m[i * 8192:(i + 1) * 8192]) == 8192) if len(m) >= 8192 else np.ones(4097)
    band = [db(np.sqrt(s[(f >= lo) & (f < hi)].sum() / s.sum())) for lo, hi in ((20, 120), (120, 500), (500, 2000), (2000, 6000), (6000, 20000))]
    d2 = np.abs(np.diff(y, 2, axis=0)).max() if len(y) > 3 else 0
    print("%6.1f s  rms %6.1f  peak %6.1f  dc %+.4f  L-R %+5.1f  crest step %.2f  bands %s" % (a, db(np.sqrt((y ** 2).mean())), db(np.abs(y).max()), y.mean(), db(np.sqrt((y[:, 0] ** 2).mean())) - db(np.sqrt((y[:, 1] ** 2).mean())), d2, " ".join("%4.0f" % b for b in band)))
