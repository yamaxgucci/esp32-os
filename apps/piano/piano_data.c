/*
 * The instrument, made by tools/pno/pack.py from the Salamander Grand Piano of
 * Alexander Holm (CC BY 3.0, see LICENSING.md), inside the program: one file
 * to put on a board.  Read by whole words, so on a chip without memory outside
 * it stays in flash.
 */
#ifdef PNO_SMALL
#define PLACE ".section .cold_rodata.pno, \"a\"\n"
#define NAME "apps/piano/piano32.pno"
#else
#define PLACE ".section .rodata.pno, \"a\"\n"
#define NAME "apps/piano/piano.pno"
#endif
__asm__(PLACE ".align 4\n.global piano_data\npiano_data:\n.incbin \"" NAME "\"\n.global piano_data_end\npiano_data_end:\n.text\n");
