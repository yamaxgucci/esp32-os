// SPDX-License-Identifier: Apache-2.0
// The program as a page:  node host/web.mjs OUT.html [MUSICGEN.BNK] [clang] [small | MUSICGEN.VOX]
// small: what a board without external memory plays (MG_SMALL), its one speaker included.
// The page carries everything in it.  With a bank inside it must not be passed on: see ../README.md.
import fs from 'fs'; import os from 'os'; import path from 'path'; import { spawnSync } from 'child_process'; import { fileURLToPath } from 'url';
const [, , out, bank, cc, last] = process.argv, small = last === 'small', vox = small ? '' : last, clang = cc || process.env.WASM_CLANG || 'clang', app = path.dirname(path.dirname(fileURLToPath(import.meta.url))), wasm = path.join(os.tmpdir(), `musicgen${process.pid}.wasm`);
const engine = '../common/musicgen';
const src = ['host/web.c', 'mg_ui.c', 'mg_font.c', ...(`player ${small ? '' : 'bridge sing '}bank live live_run synth note va styles compose vary theory math`).split(' ').map(x => `${engine}/mg_${x}.c`)];
const r = spawnSync(clang, ['--target=wasm32', '-std=gnu11', '-O2', '-nostdlib', '-ffreestanding', '-fvisibility=hidden', '-Wl,--no-entry', '-Wl,--export-dynamic', '-Wl,--strip-all', '-Wl,-z,stack-size=131072', small ? '-DMG_SMALL' : '-DMG_WIDE', '-I../../sdk/include', '-I' + engine, '-I.', ...src, '-o', wasm], { cwd: app, encoding: 'utf8' });
if (r.status !== 0) { console.error(r.stderr || r.error); process.exit(1); }
const b64 = f => fs.readFileSync(f).toString('base64'), page = fs.readFileSync(path.join(app, 'host/web.html'), 'utf8').replace(/MUSICGEN на экране|Нажмите ▶/g, x => small ? { M: 'CYD — MUSICGEN на экране', Н: 'Звук как на CYD: 18 голосов, один динамик, 8 бит. Нажмите ▶' }[x[0]] : x).replace('/*WASM*/', () => b64(wasm)).replace('/*BANK*/', () => bank ? b64(bank) : '').replace('/*VOX*/', () => vox ? b64(vox) : '');
fs.writeFileSync(out, page); console.log(`${out}: program ${fs.statSync(wasm).size >> 10} KB, page ${page.length >> 10} KB`); fs.unlinkSync(wasm);
