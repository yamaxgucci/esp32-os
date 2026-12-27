# p256-m

ECDH and ECDSA on NIST P-256, small enough for a program on a board: under 3 KB
of code on a Cortex-M, under 1 KB of stack.

- Source: https://github.com/mpg/p256-m, commit `01dc850f1dacecfcf2ee462600f2a414857b35ac`
- Author: Manuel Pégourié-Gonnard
- Licence: Apache-2.0 OR GPL-2.0-or-later (see `LICENSE`)

`p256-m.c` and `p256-m.h` are unchanged. Build with `-DMUL64_IS_CONSTANT_TIME` on
Xtensa LX6/LX7 and on x86: their 32x32 multiplication takes the same time for
any operands. Used by `apps/common/euicc`.
