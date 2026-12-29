/* wt - tables and sounds it comes with.  See wt_factory.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "wt_factory.h"

const wt_ftable wt_ftables[] = {
    { "Простые", "Basic", 0, "w<1/3?mix(sin(t),tri(x),3*w):w<2/3?mix(tri(x),saw(x),3*w-1):mix(saw(x),sqr(x),3*w-2)" },
    { "Импульс", "Pulse width", 0, "pulse(x,.5-.47*w)" },
    { "Пила ярче", "Saw opening", 1, "exp(-(n-1)*(1-w)^3)/n" },
    { "Нечёт-чёт", "Odd to even", 1, "(n%2?1:w)/n" },
    { "Дерево", "Hollow", 1, "(n%2?1:w*.3)/n^(2-w)" },
    { "Голос и-а", "Voice ee-ah", 1, "gauss(n*110,300+500*w,90)+.6*gauss(n*110,2300-1200*w,140)+.3*gauss(n*110,2900,200)+.03/n" },
    { "Голос у-э", "Voice oo-eh", 1, "gauss(n*110,320+200*w,80)+.5*gauss(n*110,700+1100*w,130)+.2*gauss(n*110,2500,220)+.03/n" },
    { "Рык", "Growl", 1, "gauss(n,2+28*w,1.5+4*w)+.6*gauss(n,7+44*w,3)+.35/n" },
    { "Синхро", "Sync", 0, "saw(frac(x*(1+7*w)))" },
    { "ЧМ 1:1", "FM 1:1", 0, "sin(t+6*w*sin(t))" },
    { "ЧМ 1:3", "FM 1:3", 0, "sin(t+4*w*sin(3*t))" },
    { "ЧМ стекло", "FM glass", 0, "sin(t+2.5*w*sin(7*t))*.8+.4*sin(4*t+w*sin(11*t))" },
    { "Складка", "Folded sine", 0, "fold(sin(t)*(1+7*w))" },
    { "Перегиб", "Bent sine", 0, "sin(1.57*(1+9*w)*sin(t))" },
    { "Ступени", "Steps", 0, "crush(sin(t),1+14*(1-w)^2)" },
    { "Орган", "Organ", 1, "n==1?1:n==2?.8*w:n==3?.7*w:n==4?.6:n==6?.4*w*w:n==8?.5*w:n==16?.2*w*w:0" },
    { "Струна", "String", 1, "abs(sin(n*pi*(.5-.44*w)))/n" },
    { "Гребёнка", "Comb", 1, "(1+cos(n*(.4+4*w)))/n" },
    { "Обертоны", "One by one", 1, "gauss(n,1+23*w,.7)" },
    { "Колокол", "Bell", 1, "(n%5==1)/n^(1.7-1.3*w)+(n%7==3)*w*.5/sqrt(n)" },
    { "Жребий", "Lottery", 1, "mix(rnd(n),rnd(n+500),w)^3/n^.7" },
    { "Квинты", "Fifths", 0, "saw(x*2)*.8+saw(x*3)*w" },
    { "Хор", "Choir", 1, "(gauss(n*130,650+300*w,160)+.4*gauss(n*130,1100+400*w,160)+.25*gauss(n*130,2700,350)+.05)*(.6+.4*rnd(n))" },
    { "Шёпот", "Whisper", 1, "rnd(n+7)*gauss(n,60+200*w,40+60*w)+.5*(n==1)" },
};
const int wt_nftables = (int)(sizeof wt_ftables / sizeof wt_ftables[0]);

/* The texts are 13 KB.  In the small build they stay in flash among the code,
 * where only whole words can be read: `far` does that. */
#if defined(WT_SMALL) && defined(__XTENSA__)
#define FAR __attribute__((section(".cold_rodata.wt"), aligned(4)))
static char far(const char *p) { const uintptr_t a = (uintptr_t)p; return (char)(*(const volatile uint32_t *)(a & ~(uintptr_t)3) >> (a & 3) * 8); }
#else
#define FAR
static char far(const char *p) { return *p; }
#endif
#define SOUND(id, cat, ru, en, ...) static const char t_##id[] FAR = __VA_ARGS__;
#include "wt_sounds.h"
#undef SOUND
#define SOUND(id, cat, ru, en, ...) { cat, ru, en, t_##id },
const wt_fpreset wt_fpresets[] = {
#include "wt_sounds.h"
};
const int wt_nfpresets = (int)(sizeof wt_fpresets / sizeof wt_fpresets[0]);

int wt_fpreset_get(int i, int en, wt_preset *to)
{
    static const char head[] = "MORPH 1\nname=";
    char  t[1800];
    int   n = 0;
    if (i < 0 || i >= wt_nfpresets) return 0;
    const char *const part[4] = { head, en ? wt_fpresets[i].en : wt_fpresets[i].ru, "\n", wt_fpresets[i].text };
    for (int k = 0; k < 4; k++) for (const char *p = part[k];; p++) { const char c = k == 3 ? far(p) : *p; if (!c) break; if (n >= (int)sizeof t) return 0; t[n++] = c; }
    return wt_preset_read(to, t, n);
}
