# QuickJS-ng for ArgonOS

The JavaScript engine of the browser. Upstream: https://github.com/quickjs-ng/quickjs,
tag `v0.18.0` (d7215b0, 1 Nov 2026), MIT (see `LICENSE`). Only the files the
engine itself needs are kept: no `qjs`, no `quickjs-libc`, no tests.

It is a modified copy, not a mirror - every change is behind a `CONFIG_*`
switch so that the upstream behaviour stays one define away, and is listed
here. Diff against the tag to see them all.

| Switch | What and why |
|---|---|
| `CONFIG_NO_FUNC_SOURCE` | Functions do not keep a copy of their own source text (it was there for `Function.prototype.toString`). A nested function's text lies inside its parent's, so a bundle was held several times over: a 486 KB script compiled to 4055 KB on the PC, 2082 KB without the copies. |
| `CONFIG_ARENA_OFF` | Small allocations go straight to the process allocator instead of the engine's 4 KB size-class pages. A page is given back only when it is entirely empty, and compiling interleaves long-lived bytecode with short-lived parser state, so the pages stay a third empty: LENTAV.JS 1966 KB with them, 1222 KB without (32-bit build). |
| `JS_ARENA_SIZE` | Made overridable (it was a fixed 4096). |

Build flags used on the board (`apps/jsbench/build.py`): `-D__DJGPP=1`
(QuickJS-ng's own switch for "no threads, no atomics, gettimeofday" - exactly
an ArgonOS process), `-DNDEBUG`, and the switches above.
