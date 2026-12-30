# Скачивает записи (390 МБ) и распаковывает их (1,2 ГБ) в PNO_DIR
# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
import json,urllib.request,re,os,sys,glob,subprocess
from concurrent.futures import ThreadPoolExecutor
D=os.path.join(os.environ.get("PNO_DIR","."),"src"); os.makedirs(D,exist_ok=True)
H={"User-Agent":"curl"}; R="sfzinstruments/SalamanderGrandPiano"
def g(u): return urllib.request.urlopen(urllib.request.Request(u,headers=H),timeout=60).read()
t=json.loads(g(f"https://api.github.com/repos/{R}/git/trees/master?recursive=1"))["tree"]
W=[]
for x in t:
    p=x["path"]; m=re.match(r"Samples/[A-G]#?\dv(\d+)\.flac$",p)
    if (m and int(m[1])%2==0) or re.match(r"Samples/(rel|pedal)",p) or p.startswith("Data/") or p=="LICENSE" or p=="README.md": W.append((p,x["size"]))
def one(w):
    p,s=w; f=os.path.join(D,os.path.basename(p))
    if os.path.exists(f) and os.path.getsize(f)==s: return 0
    for k in range(5):
        try:
            b=g(f"https://raw.githubusercontent.com/{R}/master/"+p.replace("#","%23"))
            if len(b)==s:
                open(f,"wb").write(b); return 0
        except Exception as e: err=e
    print("BAD",p); return 1
with ThreadPoolExecutor(6) as e: bad=sum(e.map(one,W))
F=os.path.join(os.path.dirname(D),"f32"); os.makedirs(F,exist_ok=True) # распаковка: нужен ffmpeg
def dec(p): return subprocess.run([os.environ.get("FFMPEG","ffmpeg"),"-v","error","-y","-threads","1","-i",p,"-af","aresample=44100:filter_size=64","-ac","2","-f","f32le",os.path.join(F,os.path.basename(p)[:-5]+".f32")]).returncode
with ThreadPoolExecutor(8) as e: bad+=sum(map(bool,e.map(dec,glob.glob(os.path.join(D,"*.flac")))))
print(len(W),sum(s for _,s in W)/1e6,"bad",bad)
