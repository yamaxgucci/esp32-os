#!/usr/bin/env python3
"""MORPH in one page: the engine and the screen as WebAssembly inside an HTML file that needs nothing else.

  python apps/morph/web/build.py [OUT.html]      build/web/morph.html if not said

The compiler is any clang with wasm32 and wasm-ld beside it: $WASM_CLANG, or the one that comes with Unity's WebGL.
Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""
import base64, glob, os, shutil, subprocess, sys, tempfile

root = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))
out = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(root, 'build', 'web', 'morph.html')
unity = r'C:\Program Files\Unity\Hub\Editor\*\Editor\Data\PlaybackEngines\WebGLSupport\BuildTools\Emscripten\llvm\clang.exe'
clang = os.environ.get('WASM_CLANG') or next(iter(sorted(glob.glob(unity), reverse=True)), None) or shutil.which('clang')
if not clang:
    sys.exit('no clang: set WASM_CLANG')
here = lambda *p: os.path.join(root, *p)
src = [here('apps/morph/web/web.c'), here('apps/morph/morph_ui.c'), here('apps/musicgen/mg_font.c')] + sorted(glob.glob(here('apps/common/wt/wt*.c')))
with tempfile.TemporaryDirectory() as tmp:
    wasm = os.path.join(tmp, 'morph.wasm')
    subprocess.run([clang, '--target=wasm32', '-std=gnu11', '-O3', '-ffreestanding', '-nostdlib', '-Wall', '-Wextra', '-msimd128', '-mbulk-memory',
                    '-I' + here('apps/morph/web/inc'), '-I' + here('apps/common/wt'), '-I' + here('apps/morph'), '-I' + here('apps/musicgen'), '-I' + here('sdk/include'),
                    *src, '-Wl,--no-entry', '-Wl,--strip-all', '-Wl,-z,stack-size=262144', '-o', wasm], check=True)
    code = open(wasm, 'rb').read()
page = open(here('apps/morph/web/page.html'), encoding='utf-8').read().replace('@WASM@', base64.b64encode(code).decode())
os.makedirs(os.path.dirname(out), exist_ok=True)
open(out, 'w', encoding='utf-8', newline='\n').write(page)
print('%s: %d KB, of it wasm %d KB' % (out, len(page) // 1024, len(code) // 1024))
