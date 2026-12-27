// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Balance: loudness of every track, whole and by band, here against the browser version.
//   node host/levels.mjs <path to musicgen> <mgwav built with -DMG_METER> <style> <sub> [seed] [seconds] [intensity]
// With BANK=...MUSICGEN.BNK in the environment: with the rendered sounds on both sides.
import path from 'path'; import { pathToFileURL } from 'url'; import { spawnSync } from 'child_process'; import fs from 'fs'; import os from 'os';
const [, , src, exe, style, sub, seed = '5', sec = '50', int = '.9'] = process.argv; const L = await import(pathToFileURL(path.join(src, 'tools/lib.js')));
const p = { intensity: +int, valence: -.3, tension: .6 }, c = new L.Composer({ style, sub, seed, opts: { analog: true, real: !!process.env.BANK } }), sr = 22050, s = L.newSynth(sr, c.tracks), M = c.tracks.map(() => [0, 0, 0, 0]), z = c.tracks.map(() => [0, 0]);
s.event({ type: 'setup', fx: L.fxFor(c.P), tracks: c.tracks }); let f = 0; while (f < sec * sr) { const b = c.next(p); s.push(L.toFrames(b, f, sr)); f += L.barFrames(b, sr); }
const N = Math.floor(sec * sr / 32) * 32, l = new Float32Array(32), r = new Float32Array(32); let bus = 0;
for (let o = 0; o < N; o += 32) { s.meter = {}; s.render(l, r, 0, 32); for (const k in s.meter) { const q = M[k], y = z[k]; for (const x of s.meter[k]) { y[0] += (x - y[0]) * .108; y[1] += (x - y[1]) * .435; q[0] += x * x; q[1] += y[0] ** 2; q[2] += (y[1] - y[0]) ** 2; q[3] += (x - y[1]) ** 2; } } }
const wav = path.join(os.tmpdir(), `mglev_${style}_${sub}.wav`), q = spawnSync(exe, [wav, style, sub, seed, sec, int, -.3, .6].map(String), { encoding: 'utf8' }), C = Object.fromEntries(q.stdout.trim().split(/\r?\n/).map(x => x.split(' ')).map(([k, ...v]) => [k, v.map(Number)])); fs.unlinkSync(wav);
const db = x => 10 * Math.log10(x + 1e-12), out = [];
c.tracks.forEach((t, i) => { const a = M[i].map(x => db(x / N)), b = (C[t.id] || [0, 0, 0, 0]).map(db); if (a[0] < -70 && b[0] < -70) return; out.push(`  ${t.id.padEnd(7)} ${String(t.syn || 'gm' + t.prog).padEnd(12)} js ${a[0].toFixed(1).padStart(6)}  diff ${(b[0] - a[0]).toFixed(1).padStart(6)}   bands ${[1, 2, 3].map(k => ((b[k] - b[0]) - (a[k] - a[0])).toFixed(1).padStart(6)).join(' ')}`); });
console.log(`${style}/${sub}\n${out.join('\n')}`);
