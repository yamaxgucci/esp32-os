/*
 * Force-included into every engine file built for the board.
 *
 * The engine is compiled against the toolchain's own headers (newlib), but
 * stdio at run time is apps/common/libc's.  newlib spells stdout and stderr
 * as macros into its per-thread reentrancy structure, which this process
 * does not have; the shim spells them as plain variables.  So the macros go
 * and the variables are named instead - the pointer only ever reaches the
 * shim's own fprintf/fputs.
 */
#include <stdio.h>
#undef stdout
#undef stderr
extern FILE *stdout;
extern FILE *stderr;
