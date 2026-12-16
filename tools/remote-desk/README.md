# remote-desk: a person's hands on another Linux machine, over SSH

Made 16 Dec 2026 to find why the shop's "Add board" failed on a Linux Mint
laptop with a CYD on its cable: the same page, the same board, driven from
here the way he drives it - his own Chrome, his own clicks.

Needs on the far machine only what a desktop Linux already has: an X11
session (`:0`), `python3` with PIL, `libX11` and `libXtst`.  No root, nothing
installed.  Wayland sessions are not supported.

| file | runs on | does |
|---|---|---|
| `desk.py` | far machine | screenshots (PIL), mouse along a curve with tremble and overshoot, clicks, typing, key combos, wheel - through XTEST, as a real device |
| `desk.sh` | here (Git Bash) | `desk.sh user@host <desk.py command>`, `install`, `reset` |
| `boardreset.py` | far machine | resets the board on the cable as its reset button does (RTS up alone; DTR low, so a normal boot) |
| `serialtcp.py` | far machine | the board's port on 127.0.0.1:7777 for an SSH tunnel (`reset N` reboots it first and drops the boot text) - for `store/web/test/cable-harness.mjs` on the `store` branch |

```bash
tools/remote-desk/desk.sh max@192.168.0.184 install
tools/remote-desk/desk.sh max@192.168.0.184 shot 1 > screen.png      # then look at it
tools/remote-desk/desk.sh max@192.168.0.184 click 230 62 -- key ctrl+a -- type example.com -- key Return
tools/remote-desk/desk.sh max@192.168.0.184 reset                   # Chrome must not hold the port
```

Commands of `desk.py` (several in one call, separated by `--`):
`shot [scale]`, `shot-crop x0 y0 x1 y1`, `pos`, `move X Y`, `click X Y [button]`,
`dbl X Y`, `type TEXT` (latin layout is locked for it), `key COMBO...`
(`ctrl+shift+r`, `Return`, `F10`), `scroll X Y N`, `wait S`.

Rules learned with it:
- Start every test from a rebooted board (`reset`), as the person starts -
  a board left at a prompt by the last try passes what his fails.
- A page's console is the best witness: the shop's `link.js` traces every
  byte of a cable with `localStorage["argon-trace"] = "1"` (type it into
  DevTools with `desk.py`); remove the flag afterwards.
- The page holds the port while it is open; navigate it to `about:blank`
  before `reset` or `serialtcp.py`.
