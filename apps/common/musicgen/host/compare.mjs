// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Holds the C composer to the browser version, note for note.
//   node host/compare.mjs <path to musicgen> <mgdump> [style] [bars]      VOX=file: lo-fi with the voice
import path from 'path'; import { pathToFileURL } from 'url'; import { spawnSync } from 'child_process';
const [, , src, exe, only, bars = 96] = process.argv; const load = f => import(pathToFileURL(path.join(src, f)));
const { Composer, STYLES } = await load('src/composer.js'); await load('src/all.js'); const { VOXN } = await load('src/voice.js'); let runs = 0, bad = 0, notes = 0;
const near = (a, b) => { const x = a.split(' '), y = b.split(' '); return x.length === y.length && x.every((q, i) => q === y[i] || Number.isFinite(+q) && Math.abs(q - y[i]) < 2.5e-4); };
const MODES = ['locrian', 'phrygian', 'hijaz', 'harmonic', 'aeolian', 'dorian', 'mixolydian', 'ionian', 'lydian'];
for (const st of Object.values(STYLES)) if (!only || only === 'all' || only === st.id) for (const sub of st.subs) for (const [free, real] of st.id === 'wasteland' ? [[0, 0], [1, 0], [0, 1], [1, 1]] : [[0, 0]]) for (const [seed, i, v, t] of [['1', .05, -1, 0], ['77', .3, -.4, .4], ['5012', .6, .2, .5], ['9', 1, 1, 1], ['31337', .85, -.8, .9], ['420', .45, .6, .2]]) {
  const c = new Composer({ style: st.id, sub: sub.id, seed, opts: { analog: true, free: !!free, real: !!real, voice: !!process.env.VOX } }), out = [];
  for (let k = 0; k < +bars; k++) {
    const b = c.next({ intensity: i, valence: v, tension: t, soft: k % 16 > 11 }); out.push(`B ${k} ${b.bpm.toFixed(6)} ${b.chord[0]} ${MODES.indexOf(b.mode)}`);
    for (const e of b.events) { const id = c.tracks[e.tr].id; if (e.type === 'n') { notes++; out.push(`n ${id} ${e.t.toFixed(5)} ${e.d.toFixed(5)} ${e.p} ${e.v} ${(e.slide ? 1 : 0) + (e.acc ? 2 : 0) + (e.va !== undefined && c.tracks[e.tr].syn === 't:v.scat' ? 1000 + VOXN[e.va].u * 5 + VOXN[e.va].i : 0)}`); } else out.push(`${e.type === 'cc' ? 'c' : 'p'} ${id} ${e.t.toFixed(5)} ${e.cc || 0} ${e.v.toFixed(4)}`); }
  }
  const r = spawnSync(exe, [st.id, sub.id, seed, bars, i, v, t, free, real].map(String), { encoding: 'utf8', maxBuffer: 1 << 28 }), q = r.stdout.split(/\r?\n/).filter(Boolean); runs++;
  let k = 0; while (k < out.length && k < q.length && near(out[k], q[k])) k++;
  if (k < out.length || q.length !== out.length) { bad++; const bar = out.slice(0, k + 1).filter(x => x[0] === 'B').pop(); console.log('DIFF', st.id, sub.id, seed, 'free', free, 'real', real, 'in', bar, '\n   js:', out.slice(k, k + 3).join(' | '), '\n   c: ', q.slice(k, k + 3).join(' | '), r.stderr.slice(0, 200)); }
}
console.log(`${runs} pieces of ${bars} bars, ${notes} notes, ${bad} differ`); process.exit(bad ? 1 : 0);
