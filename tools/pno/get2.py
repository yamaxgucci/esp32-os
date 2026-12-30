# Другие рояли: скачивает и раскладывает их слои так, как будто это записи первого.
#   headroom - Headroom Piano, Bengt Nilsson, Yamaha C3, CC BY 4.0, близкие микрофоны, 72 МБ
#   splendid - Splendid Grand Piano, Akai, Steinway, 77 МБ. В описании сказано «public domain», но текста лицензии
#              нет: в git и в магазин то, что из него сделано, не класть (Максим, 29.12.2026: у себя пусть будет)
# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
import json,urllib.request,os,re,subprocess,sys
from concurrent.futures import ThreadPoolExecutor
from lib import DIR,name
FF=os.environ.get("FFMPEG","ffmpeg")
LAYER={2:0,4:0,6:1,8:1,10:2,12:2,14:3,16:3} # слой первого рояля: какой из четырёх этого
def g(u): return urllib.request.urlopen(urllib.request.Request(u,headers={"User-Agent":"curl"}),timeout=60).read()
def get(d,repo,path):
    f=os.path.join(d,"src",os.path.basename(path))
    if not os.path.exists(f): open(f,"wb").write(g(f"https://raw.githubusercontent.com/sfzinstruments/{repo}/master/"+urllib.request.quote(path)))
    return f
def headroom(d,k): return [(get(d,"BengtNilsson.HeadroomPiano",f"Samples/HEADROOM PIANO LEVEL{l} CLOSE {k}.flac"),k) for l in (1,2,4,5)]
def splendid(d,k):
    r=[]
    for n in ("PP","MP","MF","FF"):
        for q in re.finditer(r"lokey=(\d+) hikey=(\d+) pitch_keycenter=(\d+).*?sample=(.*?)\.\$EXT",open(get(d,"SplendidGrandPiano",f"Data/{n}.txt")).read()):
            if int(q[1])<=k<=int(q[2]): r.append((get(d,"SplendidGrandPiano",f"Samples/{q[4]}.flac"),int(q[3])))
    return r
def one(a):
    who,k=a; d=os.path.join(DIR,who.__name__)
    for l,(f,c) in enumerate(who(d,k)):
        r=round(44100*2**((k-c)/12)) # запись другой клавиши - со сдвигом; тишина впереди: по ней слои совмещаются
        for v,q in LAYER.items():
            if q==l and subprocess.run([FF,"-v","error","-y","-threads","1","-i",f,"-af",f"aresample=44100:filter_size=64,asetrate={r},aresample=44100:filter_size=64,adelay=30|30","-ac","2","-f","f32le",os.path.join(d,"f32",f"{name(k)}v{v}.f32")]).returncode: return 1
    return 0
for who in (headroom,splendid):
    if sys.argv[1:] and who.__name__ not in sys.argv[1:]: continue
    for s in ("src","f32"): os.makedirs(os.path.join(DIR,who.__name__,s),exist_ok=True)
    with ThreadPoolExecutor(4) as e: print(who.__name__,"bad",sum(e.map(one,[(who,k) for k in range(21,69,3)])),flush=True)
