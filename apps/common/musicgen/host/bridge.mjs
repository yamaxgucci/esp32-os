// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Holds the crossings between pieces to the browser version, note for note.
//   node host/bridge.mjs <path to musicgen> <mgdump> [pairs] [seconds] [part/of]
import path from 'path'; import { pathToFileURL } from 'url'; import { spawnSync } from 'child_process';
const [, , src, exe, pairs = 100, sec = 8, part = '0/1'] = process.argv, [pi, pn] = part.split('/').map(Number); const load = f => import(pathToFileURL(path.join(src, f)));
const { Composer, STYLES } = await load('src/composer.js'); await load('src/all.js'); const { Bridge } = await load('src/bridge.js'); const { Rng } = await load('src/theory.js');
const near = (a, b) => { const x = a.split(' '), y = b.split(' '); return x.length === y.length && x.every((q, i) => q === y[i] || Number.isFinite(+q) && Math.abs(q - y[i]) < 2.5e-4); };
const MODES = ['locrian', 'phrygian', 'hijaz', 'harmonic', 'aeolian', 'dorian', 'mixolydian', 'ionian', 'lydian'], bits = l => l.reduce((s, x) => s | 1 << x, 0), all = Object.values(STYLES);
let bad = 0, runs = 0, notes = 0; const len = {};
for (let k = 0; k < +pairs; k++) if (k % pn === pi) {
  const R = new Rng('pair' + k), A = R.pick(all), B = R.pick(all), sa = R.pick(A.subs).id, sb = R.pick(B.subs).id, z = String(R.i(1, 9999)), y = String(R.i(1, 9999)), bars = R.i(4, 30), real = R.i(0, 1), free = R.i(0, 1), P = { intensity: Math.round(R.r(5, 100)) / 100, valence: Math.round(R.r(-100, 100)) / 100, tension: Math.round(R.r(0, 100)) / 100, soft: false };
  const o = { analog: true, free: !!free, real: !!real }, a = new Composer({ style: A.id, sub: sa, seed: z, opts: o }), b = new Composer({ style: B.id, sub: sb, seed: y, opts: o }), out = [], used = new Set();
  const show = (c, r, w, i) => { out.push(`${w} ${i} ${r.bpm.toFixed(6)} ${r.chord.join()} ${MODES.indexOf(r.mode)}`); for (const e of r.events) { const id = c.tracks[e.tr].id; if (e.type === 'n') { notes++; out.push(`n ${id} ${e.t.toFixed(5)} ${e.d.toFixed(5)} ${e.p} ${e.v} ${(e.slide ? 1 : 0) + (e.acc ? 2 : 0) + (e.hide ? 8 : 0)}`); } else out.push(`${e.type === 'cc' ? 'c' : 'p'} ${id} ${e.t.toFixed(5)} ${e.cc || 0} ${e.v.toFixed(4)}`); } };
  for (let i = 0; i < bars; i++) { const r = a.next({ ...P, soft: i % 16 > 11 }); show(a, r, 'B', i); if (i >= bars - 4) for (const e of r.events) if (e.type === 'n') used.add(a.tracks[e.tr].id); }
  const g = new Bridge(a, b, { sec: +sec, params: P, used }); len[g.n] = (len[g.n] || 0) + 1;
  for (let u = 0; ; u++) { const r = g.next(P), one = (l, w, c) => l.forEach((x, i) => { show(c, x, w, u * 10 + i); out.push(`k ${x.key}` + x.lay.map(q => ` ${q.a.toFixed(4)} ${q.b.toFixed(4)}`).join('') + x.cut.map(q => ` ${q.t.toFixed(4)} ${bits(q.pcs)}`).join('') + ` ${bits(x.pit)} ${bits(x.hang)}`); }); if (u >= g.q && u >= g.home) { one(r.b, 'N', b); one(r.a, 'O', a); } else { one(r.a, 'O', a); one(r.b, 'N', b); } if (r.done) break; }
  for (let i = 0; i < 8; i++) show(b, b.next(P), 'B', i);
  const r = spawnSync(exe, [A.id, sa, z, bars, P.intensity, P.valence, P.tension, free, real, B.id, sb, y, sec].map(String), { encoding: 'utf8', maxBuffer: 1 << 28 }), q = r.stdout.split(/\r?\n/).filter(Boolean); runs++;
  let i = 0; while (i < out.length && i < q.length && near(out[i], q[i])) i++;
  if (i < out.length || q.length !== out.length) { bad++; if (bad < 6) console.log('DIFF', k, A.id, sa, z, '->', B.id, sb, y, 'after', bars, JSON.stringify(P), 'free', free, 'real', real, 'steps', g.n, 'in', out.slice(0, i + 1).filter(x => /^[BON] /.test(x)).pop(), '\n   js:', out.slice(i, i + 3).join(' | '), '\n   c: ', q.slice(i, i + 3).join(' | '), r.stderr.slice(0, 200)); }
}
console.log(`${runs} crossings, ${notes} notes, ${bad} differ; steps: ${JSON.stringify(len)}`); process.exit(bad ? 1 : 0);
