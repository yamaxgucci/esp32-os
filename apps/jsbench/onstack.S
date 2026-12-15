/*
 * ArgonOS - run a function on a stack the application allocated itself.
 *
 *   void argon_call_on_stack(void *top, void (*fn)(void *), void *arg);
 *
 * A task's own stack is internal SRAM and at most 64 KB; QuickJS's parser
 * recurses once per nesting level of the source and minified bundles need far
 * more than that with Xtensa's register-window frames (a 241 KB chunk
 * overflowed 24 KB).  So the engine runs on a stack in extended memory.
 *
 * The rule that comes with it: code running on that stack must not reach a
 * flash operation (file I/O on C:, a cache-off section), because PSRAM is
 * read through the cache that such an operation turns off.  The engine only
 * computes; the caller reads files before and prints after.
 *
 * Windowed ABI, the same technique as ESP-IDF's esp_execute_shared_stack_
 * function (expression_with_stack_asm.S), without its setjmp/longjmp:
 *
 *  1. Spill every register window to its own stack.  After this only our
 *     frame is live, so nothing older can be spilled later relative to the
 *     new stack pointer - the window overflow handlers locate a frame's save
 *     area from the stack pointer of the frame above it.
 *  2. Save our a1, point a1 at the new stack, and call fn with CALLX4.  A
 *     call4 frame is spilled by the 4-register overflow handler, which writes
 *     only below the callee's stack pointer - on the new stack.  (A call8 would
 *     also write our a4-a7 to an "extra save area" found through [a1 - 12],
 *     which on a fresh stack is not ours to read.)
 *  3. On return our a0-a3 are back (from the new stack if they were spilled);
 *     restore a1 from the saved copy and return normally - our caller's frame
 *     was spilled in step 1 relative to the original a1, which is where the
 *     underflow handler will now look for it.
 *
 * Not reentrant: one saved stack pointer for the process.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */

    .data
    .align  4
argon_saved_sp:
    .word   0

    .text
    .literal_position

/* A chain of CALL12s eight deep rotates through 96 registers - more than
 * the 64 physical ones - so every older live window overflows to memory. */
    .align  4
    .type   argon_spill_8, @function
argon_spill_8:
    entry   a1, 48
    retw
    .align  4
    .type   argon_spill_7, @function
argon_spill_7:
    entry   a1, 48
    call12  argon_spill_8
    retw
    .align  4
    .type   argon_spill_6, @function
argon_spill_6:
    entry   a1, 48
    call12  argon_spill_7
    retw
    .align  4
    .type   argon_spill_5, @function
argon_spill_5:
    entry   a1, 48
    call12  argon_spill_6
    retw
    .align  4
    .type   argon_spill_4, @function
argon_spill_4:
    entry   a1, 48
    call12  argon_spill_5
    retw
    .align  4
    .type   argon_spill_3, @function
argon_spill_3:
    entry   a1, 48
    call12  argon_spill_4
    retw
    .align  4
    .type   argon_spill_2, @function
argon_spill_2:
    entry   a1, 48
    call12  argon_spill_3
    retw
    .align  4
    .type   argon_spill_1, @function
argon_spill_1:
    entry   a1, 48
    call12  argon_spill_2
    retw

    .align  4
    .global argon_call_on_stack
    .type   argon_call_on_stack, @function
argon_call_on_stack:
    /* a2 = top of the new stack, a3 = fn, a4 = arg.  64: the frame holds the
     * extra save area a CALL12 needs for our a4-a11, as gcc would size it. */
    entry   a1, 64
    call12  argon_spill_1           /* a2-a4 are ours; call12 leaves them  */
    movi    a5, argon_saved_sp
    s32i    a1, a5, 0               /* our own stack pointer, for after    */
    movi    a5, -16
    and     a2, a2, a5              /* 16-byte aligned...                  */
    addi    a2, a2, -32             /* ...with room above for save areas  */
    mov     a6, a4                  /* fn's first argument (a2 after call4)*/
    mov     a1, a2                  /* from here on: the new stack        */
    callx4  a3
    movi    a2, argon_saved_sp
    l32i    a1, a2, 0               /* back to the task's stack           */
    retw

    .size   argon_call_on_stack, . - argon_call_on_stack
