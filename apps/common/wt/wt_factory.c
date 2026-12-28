/* wt - tables and sounds it comes with.  See wt_factory.h.
 * The loudness of the sounds (`vol`) is set by measurement: apps/morph/host/level.c.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0 */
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

#define SAWS "osc1=p:exp(-(n-1)*(1-w)^3)/n\nosc2=p:exp(-(n-1)*(1-w)^3)/n\na.pos=1000\nb.pos=1000\n"
const wt_fpreset wt_fpresets[] = {
    { WC_BASS, "Бас с рыком", "Growl bass",
      "osc1=p:gauss(n,2+28*w,1.5+4*w)+.6*gauss(n,7+44*w,3)+.35/n\nosc2=w:fold(sin(t)*(1+7*w))\na.pos=150\na.oct=-1\na.uni=3\na.det=180\na.width=500\ns.on=1\ns.level=700\n"
      "f1.type=8\nf1.cut=620\nf1.res=250\nf1.drive=350\ne1.sus=900\ne1.rel=180\ne2.dec=430\ne2.sus=200\nl1.sync=1\nl1.div=10\nmode=1\nglide=140\n"
      "mod=lfo1>a.pos 45 via m1\nmod=env2>a.pos 25\nmod=env2>f1.cut 20\nm1=600\nd.on=1\nd.type=2\nd.drive=250\nd.tone=750\nk.on=1\nk.amt=400\nvol=474\n" },
    { WC_BASS, "Риз", "Reese",
      SAWS "b.on=1\na.oct=-1\nb.oct=-1\na.uni=2\nb.uni=2\na.det=420\nb.det=330\nb.fine=9\na.width=600\nb.width=600\ns.on=1\ns.level=600\n"
      "f1.type=1\nf1.cut=560\nf1.res=250\nf1.drive=300\ne1.sus=1000\ne1.rel=200\nmode=2\nglide=170\nl1.rate=300\nmod=lfo1>f1.cut 8 bi\nmod=m1>f1.cut 35\nvol=696\n" },
    { WC_BASS, "Кислота", "Acid",
      "osc1=w:saw(x)\nosc2=w:sqr(x)\na.oct=-1\nf1.type=8\nf1.cut=430\nf1.res=820\nf1.drive=400\nf1.key=300\ne1.dec=480\ne1.sus=600\ne1.rel=130\ne2.dec=390\ne2.sus=0\nmode=2\nglide=200\n"
      "mod=env2>f1.cut 38\nmod=m1>f1.cut 30\nmod=vel>f1.res 10\nd.on=1\nd.type=0\nd.drive=300\ny.on=1\ny.mix=150\ny.div=8\nvol=600\n" },
    { WC_BASS, "ЧМ-бас", "FM bass",
      "osc1=w:sin(t)\nosc2=w:sin(t)\na.oct=-1\nb.on=0\nb.oct=0\na.warp=7\na.amt=250\na.rand=0\nb.rand=0\nf1.cut=850\ne1.dec=520\ne1.sus=400\ne1.rel=190\ne2.dec=380\ne2.sus=150\nmod=env2>a.amt 45\nmod=vel>a.amt 15\nmod=m1>b.semi 12\ns.on=1\ns.level=400\nvol=796\n" },
    { WC_BASS, "Воббл", "Wobble",
      "osc1=p:gauss(n*110,300+500*w,90)+.6*gauss(n*110,2300-1200*w,140)+.3*gauss(n*110,2900,200)+.03/n\nosc2=w:saw(x)\nb.on=1\na.oct=-1\nb.oct=-1\nb.uni=3\nb.det=250\nb.level=550\na.uni=3\ns.on=1\ns.level=700\ns.route=3\n"
      "f1.type=1\nf1.cut=420\nf1.res=450\nf1.drive=450\ne1.sus=1000\ne1.rel=150\nl1.sync=1\nl1.div=12\nmode=2\nglide=120\nmod=lfo1>f1.cut 32\nmod=lfo1>a.pos 90\nmod=m1>f1.cut 25\nd.on=1\nd.drive=350\nk.on=1\nvol=433\n" },
    { WC_BASS, "Толстый бас", "Fat bass",
      "osc1=w:saw(x)\nosc2=w:pulse(x,.5-.47*w)\na.oct=-1\na.rand=0\nb.on=1\nb.oct=-1\nb.fine=7\nb.pos=250\nb.level=600\nb.rand=0\ns.on=1\ns.level=750\ns.shape=0\n"
      "f1.type=8\nf1.cut=330\nf1.res=350\nf1.drive=420\nf1.key=300\ne1.att=0\ne1.dec=560\ne1.sus=700\ne1.rel=190\ne2.att=0\ne2.dec=360\ne2.sus=150\nmode=2\nglide=130\n"
      "mod=env2>f1.cut 34\nmod=vel>f1.cut 10\nmod=m1>f1.cut 35\nd.on=1\nd.drive=180\nd.tone=900\nvol=690\n" },
    { WC_BASS, "Таран", "Battering ram",
      "osc1=w:saw(x)\nosc2=w:saw(x)\na.oct=0\na.uni=6\na.det=407\na.width=900\nb.on=1\nb.oct=-1\nb.fine=11\nb.warp=1\nb.amt=300\nb.uni=5\nb.det=300\nb.level=943\ns.on=1\ns.shape=0\ns.oct=-1\ns.level=331\ns.route=3\nf1.type=8\nf1.cut=586\nf1.res=253\nf1.drive=528\ne1.att=0\ne1.dec=600\ne1.sus=900\ne1.rel=170\ne2.att=0\ne2.dec=430\ne2.sus=300\nmode=1\nglide=130\nd.on=1\nd.type=1\nd.drive=536\nd.tone=809\nk.on=1\nk.amt=712\nvol=620\na.level=712\nq.on=1\nq.lof=300\nq.log=20\nq.hif=774\nq.hig=67\n"
      "mod=env2>f1.cut 30\nmod=env2>b.amt 45\nmod=m1>f1.cut 30\n" },
    { WC_LEAD, "Супер-пила", "Super saw",
      "osc1=w:saw(x)\nosc2=w:saw(x)\na.uni=7\na.det=520\na.width=900\na.rand=1000\nf1.type=4\nf1.cut=340\nf1.res=0\nf1.key=1000\ne1.att=30\ne1.sus=1000\ne1.rel=320\n"
      "mod=m1>a.det 45\nq.on=1\nq.hig=20\nr.on=1\nr.mix=160\npoly=8\nvol=709\n" },
    { WC_LEAD, "Титан", "Titan",
      "osc1=w:saw(x)\nosc2=w:saw(x)\na.uni=7\na.det=460\na.width=1000\na.level=798\nb.on=1\nb.oct=-1\nb.uni=5\nb.det=380\nb.width=500\nb.level=600\ns.on=1\ns.oct=-1\ns.level=282\ns.route=3\nf1.type=0\nf1.cut=843\nf1.res=179\nf1.drive=261\nf1.key=300\ne1.att=0\ne1.dec=600\ne1.sus=850\ne1.rel=330\ne2.att=0\ne2.dec=520\ne2.sus=350\nd.on=1\nd.type=1\nd.drive=777\nd.tone=1000\nq.on=1\nq.lof=330\nq.log=-4\nq.hif=768\nq.hig=0\nk.on=1\nk.amt=540\nr.on=1\nr.size=700\nr.mix=170\npoly=6\nvol=630\n"
      "mod=env2>f1.cut 25\nmod=m1>f1.cut -40\n" },
    { WC_LEAD, "Гувер", "Hoover",
      "osc1=w:pulse(x,.5-.42*w)\nosc2=w:saw(x)\na.uni=5\na.det=600\na.width=1000\nb.on=1\nb.oct=0\nb.uni=5\nb.det=520\nb.level=551\ns.on=1\ns.shape=3\ns.oct=-1\ns.level=250\nf1.type=0\nf1.cut=850\nf1.res=0\nf1.drive=815\ne1.att=30\ne1.sus=1000\ne1.rel=260\ne3.att=0\ne3.dec=330\ne3.sus=0\nl1.rate=600\nmode=2\nglide=330\nc.on=1\nc.rate=560\nc.depth=600\nc.mix=600\nd.on=1\nd.drive=464\nd.tone=870\nk.on=1\nk.amt=850\nr.on=1\nr.mix=150\nvol=740\na.oct=0\nb.fine=7\nq.on=1\nq.lof=350\nq.log=-18\nq.hif=800\nq.hig=39\na.level=693\nd.type=1\n"
      "mod=lfo1>a.pos 80\nmod=env3>pitch -9\nmod=m1>f1.cut -40\n" },
    { WC_LEAD, "Стена пил", "Wall of saws",
      SAWS "b.on=1\na.uni=7\nb.uni=5\na.det=420\nb.det=520\nb.oct=1\nb.level=450\nn.on=1\nn.level=70\nf1.cut=880\nf1.res=100\ne1.att=90\ne1.sus=900\ne1.rel=300\nmod=m1>f1.cut -40\nmod=wheel>pitch 0 bi\nq.on=1\nq.log=-40\nq.hig=25\ny.on=1\ny.mix=180\nr.on=1\nr.mix=250\npoly=6\nvol=620\n" },
    { WC_LEAD, "Синхро-соло", "Sync lead",
      "osc1=w:saw(x)\nosc2=w:sqr(x)\na.warp=1\na.amt=250\nb.on=1\nb.oct=-1\nb.level=350\nf1.cut=850\nf1.res=200\ne1.sus=900\ne1.rel=230\ne2.att=130\ne2.dec=520\ne2.sus=250\nl1.rate=725\nl1.rise=400\nmode=2\nglide=220\nmod=env2>a.amt 55\nmod=m1>a.amt 40\nmod=lfo1>a.fine 12 bi\nmod=lfo1>b.fine 12 bi\ny.on=1\ny.mix=220\nr.on=1\nr.mix=180\nvol=781\n" },
    { WC_LEAD, "Мягкое соло", "Soft lead",
      "osc1=w:sin(t+6*w*sin(t))\nosc2=w:tri(x)\na.pos=180\nb.on=1\nb.level=400\nb.fine=6\nf1.cut=750\ne1.att=140\ne1.sus=850\ne1.rel=280\nl1.rate=715\nl1.rise=450\nmode=2\nglide=240\nmod=lfo1>pitch 1 bi via wheel\nmod=lfo1>a.fine 15 bi\nmod=lfo1>b.fine 15 bi\nmod=wheel>a.pos 40\nmod=m1>a.pos 50\ny.on=1\ny.div=7\ny.mix=200\nr.on=1\nr.mix=280\nr.decay=600\nvol=528\n" },
    { WC_LEAD, "Говорун", "Talker",
      "osc1=w:saw(x)\nosc2=w:pulse(x,.5-.47*w)\nb.on=1\nb.pos=500\na.uni=3\na.det=250\nf1.type=12\nf1.cut=200\nf1.res=600\ne1.att=100\ne1.sus=950\ne1.rel=220\nl1.sync=1\nl1.div=7\nmode=2\nglide=250\nmod=lfo1>f1.cut 60\nmod=m1>f1.cut 60\nmod=wheel>f1.cut 60\nd.on=1\nd.drive=200\ny.on=1\ny.mix=150\nr.on=1\nr.mix=150\nvol=529\n" },
    { WC_LEAD, "Свисток", "Whistle",
      "osc1=w:sin(t)\nosc2=p:rnd(n+7)*gauss(n,60+200*w,40+60*w)+.5*(n==1)\na.oct=1\nn.on=1\nn.type=1\nn.level=260\nf1.type=2\nf1.cut=620\nf1.res=900\nf1.key=1000\na.route=3\ne1.att=150\ne1.sus=850\ne1.rel=260\nl1.rate=730\nl1.rise=480\nmode=2\nglide=260\nmod=lfo1>a.fine 20 bi\nr.on=1\nr.mix=320\ny.on=1\ny.mix=150\nvol=507\n" },
    { WC_PAD, "Тёплый пэд", "Warm pad",
      SAWS "b.on=1\nb.oct=-1\na.uni=5\nb.uni=3\na.det=330\nb.det=300\nf1.cut=560\nf1.res=150\nf1.key=300\ne1.att=430\ne1.dec=600\ne1.sus=800\ne1.rel=560\ne2.att=600\ne2.sus=1000\nl1.rate=280\nl1.mode=0\nmod=env2>f1.cut 14\nmod=lfo1>f1.cut 6 bi\nmod=m1>f1.cut 30\nc.on=1\nc.mix=400\nr.on=1\nr.mix=380\nr.size=800\nr.decay=650\npoly=6\nvol=534\n" },
    { WC_PAD, "Стеклянный пэд", "Glass pad",
      "osc1=w:sin(t+2.5*w*sin(7*t))*.8+.4*sin(4*t+w*sin(11*t))\nosc2=p:gauss(n,1+23*w,.7)\nb.on=1\nb.oct=1\nb.level=300\na.uni=3\na.det=200\ne1.att=400\ne1.sus=850\ne1.rel=640\nl1.rate=250\nl2.rate=330\nl2.mode=0\nf1.cut=800\nmod=lfo1>a.pos 60\nmod=lfo2>b.pos 45\nmod=m1>a.pos 40\nmod=vel>f1.cut 12\nc.on=1\nr.on=1\nr.mix=450\nr.size=900\nr.decay=720\npoly=6\nvol=554\n" },
    { WC_PAD, "Хор", "Choir",
      "osc1=p:(gauss(n*130,650+300*w,160)+.4*gauss(n*130,1100+400*w,160)+.25*gauss(n*130,2700,350)+.05)*(.6+.4*rnd(n))\nosc2=p:gauss(n*110,320+200*w,80)+.5*gauss(n*110,700+1100*w,130)+.2*gauss(n*110,2500,220)+.03/n\n"
      "b.on=1\nb.level=500\na.uni=5\nb.uni=3\na.det=360\nb.det=300\nn.on=1\nn.type=1\nn.level=60\nf1.cut=850\ne1.att=380\ne1.sus=900\ne1.rel=480\nl1.rate=690\nl1.rise=500\nl2.rate=260\nl2.mode=0\nmod=lfo1>a.fine 9 bi\nmod=lfo1>b.fine 7 bi\nmod=lfo2>a.pos 40\nmod=m1>b.pos 90\nr.on=1\nr.mix=420\nr.size=850\nr.decay=650\npoly=6\nvol=864\n" },
    { WC_PAD, "Дрейф", "Drift",
      "osc1=p:mix(rnd(n),rnd(n+500),w)^3/n^.7\nosc2=p:(1+cos(n*(.4+4*w)))/n\nb.on=1\nb.oct=-1\na.uni=3\nb.uni=3\na.det=280\nb.det=340\nf1.type=1\nf1.cut=600\nf1.res=300\nf2.on=1\nf2.type=11\nf2.cut=500\nf2.res=400\nf2.mix=500\ne1.att=560\ne1.sus=900\ne1.rel=680\nl1.rate=200\nl2.rate=240\nl3.rate=180\nl1.mode=0\nl2.mode=0\nl3.mode=0\nmod=lfo1>a.pos 90\nmod=lfo2>b.pos 80\nmod=lfo3>f2.cut 35 bi\nmod=lfo2>f1.cut 14 bi\nmod=m1>f1.cut 25\nr.on=1\nr.mix=450\nr.size=1000\nr.decay=760\npoly=5\nvol=530\n" },
    { WC_PAD, "Дутый пэд", "Breath pad",
      "osc1=p:(n%2?1:w*.3)/n^(2-w)\nosc2=w:sin(t)\na.pos=350\nb.on=1\nb.oct=1\nb.level=200\nn.on=1\nn.type=1\nn.level=230\nn.route=1\nf2.on=1\nf2.type=2\nf2.cut=600\nf2.res=500\nf2.key=1000\nf.par=1\nf1.cut=700\ne1.att=330\ne1.sus=850\ne1.rel=450\nl1.rate=700\nl1.rise=520\nmod=lfo1>a.fine 8 bi\nmod=m1>n.level 40\nmod=wheel>f1.cut 25\nr.on=1\nr.mix=380\nr.decay=620\nvol=412\n" },
    { WC_KEYS, "Электропиано", "Electric piano",
      "osc1=w:sin(t)\nosc2=w:sin(t)\na.warp=7\na.amt=120\nb.on=0\nb.oct=0\na.rand=0\nb.rand=0\nb.semi=0\ns.on=1\ns.shape=0\ns.oct=0\ns.level=200\nn.on=0\nf1.cut=820\ne1.att=0\ne1.dec=700\ne1.sus=0\ne1.rel=330\ne2.att=0\ne2.dec=480\ne2.sus=100\nvel=700\nl1.rate=690\nl1.mode=0\nmod=env2>a.amt 22 via vel\nmod=lfo1>pan 35 bi\nmod=m1>a.amt 30\nc.on=1\nc.mix=300\nr.on=1\nr.mix=170\npoly=12\nvol=615\n" },
    { WC_KEYS, "Щипок", "Pluck",
      "osc1=w:saw(x)\nosc2=w:sqr(x)\nb.on=1\nb.oct=1\nb.level=350\na.uni=3\na.det=250\nf1.type=1\nf1.cut=380\nf1.res=250\nf1.key=500\ne1.att=0\ne1.dec=560\ne1.sus=0\ne1.rel=420\ne2.att=0\ne2.dec=400\ne2.sus=0\nmod=env2>f1.cut 45\nmod=vel>f1.cut 12\nmod=m1>f1.cut 30\ny.on=1\ny.div=8\ny.mix=250\nr.on=1\nr.mix=220\npoly=10\nvol=700\n" },
    { WC_KEYS, "Колокола", "Bells",
      "osc1=p:(n%5==1)/n^(1.7-1.3*w)+(n%7==3)*w*.5/sqrt(n)\nosc2=w:sin(t)\nb.on=1\nb.oct=2\nb.semi=5\nb.fine=30\nb.level=300\na.pos=500\nf1.on=0\ne1.att=0\ne1.dec=780\ne1.sus=0\ne1.rel=700\ne2.att=0\ne2.dec=560\ne2.sus=0\nmod=env2>a.pos 45\nmod=env2>b.level 40\nmod=m1>a.pos 40\nr.on=1\nr.mix=350\nr.decay=650\npoly=12\nvol=582\n" },
    { WC_KEYS, "Орган", "Organ",
      "osc1=p:n==1?1:n==2?.8*w:n==3?.7*w:n==4?.6:n==6?.4*w*w:n==8?.5*w:n==16?.2*w*w:0\nosc2=w:sin(t)\na.pos=600\na.oct=-1\na.rand=1000\nf1.on=0\ne1.att=30\ne1.sus=1000\ne1.rel=120\nvel=0\nl1.rate=745\nl1.mode=0\nmod=lfo1>a.fine 9 bi\nmod=lfo1>pan 30 bi\nmod=lfo1>a.level 8 bi\nmod=m1>a.pos 40\nmod=wheel>l1.rate -30\nd.on=1\nd.type=2\nd.drive=180\nd.tone=700\nc.on=1\nc.rate=560\nc.mix=350\nr.on=1\nr.mix=200\npoly=12\nvol=495\n" },
    { WC_KEYS, "Струны", "Plucked string",
      "osc1=p:abs(sin(n*pi*(.5-.44*w)))/n\nosc2=w:noise()\na.pos=700\na.level=350\nn.on=1\nn.type=0\nn.level=900\nf1.type=9\nf1.cut=370\nf1.res=990\nf1.key=1000\ne1.att=0\ne1.sus=1000\ne1.rel=480\ne2.att=0\ne2.dec=150\ne2.sus=0\nn.level=0\na.level=0\nmod=env2>n.level 90\nmod=env2>a.level 50\nmod=m1>f1.res -20\nk.on=1\nk.amt=600\nr.on=1\nr.mix=250\npoly=10\nvol=1000\n" },
    { WC_KEYS, "Клавинет", "Clav",
      "osc1=w:pulse(x,.5-.47*w)\nosc2=w:saw(x)\na.pos=700\nf1.type=7\nf1.cut=680\nf1.res=500\nf2.on=1\nf2.type=4\nf2.cut=330\nf2.res=200\ne1.att=0\ne1.dec=560\ne1.sus=0\ne1.rel=150\ne2.att=0\ne2.dec=380\ne2.sus=0\nl1.rate=560\nl1.mode=0\nmod=env2>f1.cut 25 via vel\nmod=env2>a.pos -30\nmod=lfo1>f1.cut 14 bi via m1\nh.on=1\nh.mix=350\npoly=10\nvol=934\n" },
    { WC_FX, "Шаги", "Gated steps",
      SAWS "b.on=1\nb.semi=7\na.uni=3\nb.uni=3\nf1.type=8\nf1.cut=480\nf1.res=500\ne1.sus=1000\ne1.rel=300\nl1.sync=1\nl1.div=4\nl1.mode=0\nl2.sync=1\nl2.div=3\nl2.mode=0\n"
      "lfo1=sffffffff20202020ffffffffb0b0b0b000000000ffffffff80808080ffffffff\nlfo2=s404040409090909020202020ffffffff60606060a0a0a0a030303030e0e0e0e0\nmod=lfo1>vol -0\nmod=lfo1>a.level 75\nmod=lfo1>b.level 60\na.level=0\nb.level=0\nmod=lfo2>f1.cut 35\nmod=m1>f1.res 40\ny.on=1\ny.div=8\ny.mix=300\nr.on=1\nr.mix=250\nvol=640\n" },
    { WC_FX, "Ветер", "Wind",
      "a.on=0\nn.on=1\nn.type=1\nn.level=900\nf1.type=3\nf1.cut=550\nf1.res=700\nf2.on=1\nf2.type=0\nf2.cut=800\ne1.att=620\ne1.sus=1000\ne1.rel=720\nl1.rate=200\nl2.rate=310\nl1.mode=0\nl2.mode=0\nmod=lfo1>f1.cut 14 bi\nmod=lfo2>f1.cut 9 bi\nmod=lfo2>pan 60 bi\nmod=note>f1.cut 40 bi\nmod=m1>f1.res 30\nr.on=1\nr.mix=300\nvol=1000\n" },
    { WC_FX, "Взлёт", "Riser",
      "osc1=w:saw(x)\nosc2=w:sqr(x)\nb.on=1\na.uni=7\na.det=600\nb.uni=5\nb.det=600\nn.on=1\nn.level=300\nf1.type=1\nf1.cut=300\nf1.res=400\ne1.att=300\ne1.sus=1000\ne1.rel=500\ne2.att=740\ne2.sus=1000\nl1.sync=1\nl1.div=13\nmod=env2>f1.cut 65\nmod=env2>pitch 24\nmod=env2>n.level 40\nmod=lfo1>vol -40 via env2\nr.on=1\nr.mix=350\ny.on=1\ny.mix=200\npoly=4\nvol=517\n" },
    { WC_FX, "Бочка", "Kick",
      "osc1=w:sin(t)\nosc2=w:sin(t)\na.rand=0\na.oct=-2\nf1.on=0\ne1.att=0\ne1.hold=150\ne1.dec=430\ne1.sus=0\ne1.rel=350\ne2.att=0\ne2.dec=190\ne2.sus=0\ne3.att=0\ne3.dec=90\ne3.sus=0\nn.on=1\nn.level=0\nmod=env2>pitch 46\nmod=env3>n.level 50\nmod=m1>e1.dec 25\nd.on=1\nd.type=0\nd.drive=300\nd.tone=600\nk.on=1\nk.amt=300\nvol=513\npoly=2\n" },
    { WC_FX, "Капли", "Drips",
      "osc1=w:sin(t)\nosc2=w:sin(t)\na.level=0\nf1.on=0\ne1.sus=1000\ne1.rel=400\nl1.rate=800\nl2.rate=800\nlfo1=ffd0a880604830201408040200000000ffd0a8806048302014080402000000ff\nlfo2=s20202020202020202020202020202020d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0d0\nl3.rate=590\nl3.mode=0\nlfo3=s10e06090c02040f0307080a0d05000b010e06090c02040f0307080a0d05000b0\nmod=lfo1>a.level 80\nmod=lfo1>a.semi 9\nmod=lfo3>pitch 24\nmod=lfo2>a.pan 50 bi\nmod=m1>l1.rate 20\ny.on=1\ny.div=8\ny.fb=600\ny.mix=400\nr.on=1\nr.mix=400\nr.decay=600\nvol=598\npoly=6\n" },
    { WC_FX, "Бездна", "Abyss",
      "osc1=w:saw(x)\nosc2=w:saw(x)\na.oct=0\na.uni=7\na.det=363\na.width=1000\nb.on=1\nb.oct=-1\nb.uni=5\nb.det=420\nb.level=447\nb.width=500\ns.on=1\ns.oct=-1\ns.level=250\ns.route=3\nn.on=1\nn.type=1\nn.level=90\nf1.type=8\nf1.cut=701\nf1.res=419\nf1.drive=739\ne1.att=130\ne1.dec=700\ne1.sus=850\ne1.rel=520\ne2.att=430\ne2.dec=640\ne2.sus=450\nd.on=1\nd.type=1\nd.drive=800\nd.tone=735\nk.on=1\nk.amt=694\nr.on=1\nr.size=1000\nr.decay=650\nr.mix=300\npoly=4\nmode=0\nvol=690\nq.on=1\nq.lof=320\nq.log=-1\nq.hif=715\nq.hig=45\na.level=771\n"
      "mod=env2>f1.cut 45\nmod=m1>f1.cut 30\n" },
    { WC_FX, "Восьмибитный", "Eight bits",
      "osc1=w:pulse(x,.5-.47*w)\nosc2=w:crush(sin(t),1+14*(1-w)^2)\na.rand=0\nf1.on=0\ne1.att=0\ne1.dec=430\ne1.sus=500\ne1.rel=100\nl1.rate=940\nl1.mode=1\nlfo1=s00000000000000000000000055555555555555555555558080808080808080c0\nmod=lfo1>pitch 24 via m1\nmod=wheel>a.pos 80\nd.on=1\nd.type=4\nd.drive=350\nd.tone=900\nvol=600\npoly=4\n" },
};
const int wt_nfpresets = (int)(sizeof wt_fpresets / sizeof wt_fpresets[0]);

int wt_fpreset_get(int i, int en, wt_preset *to)
{
    static const char head[] = "MORPH 1\nname=";
    char  t[1800];
    int   n = 0;
    if (i < 0 || i >= wt_nfpresets) return 0;
    const char *const part[4] = { head, en ? wt_fpresets[i].en : wt_fpresets[i].ru, "\n", wt_fpresets[i].text };
    for (int k = 0; k < 4; k++) for (const char *p = part[k]; *p; p++) { if (n >= (int)sizeof t) return 0; t[n++] = *p; }
    return wt_preset_read(to, t, n);
}
