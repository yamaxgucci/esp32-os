# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# движок на C против записи: каждая нота, 4 силы
from measure import *
import subprocess,sys
PN=sys.argv[1] if len(sys.argv)>1 else 'piano.pno'; MONO='32' in PN # малый - программой play32 (PNO_SMALL), против более громкой стороны записи
def one(k):
    ev=[];X={};r=[]
    for vel,v in ((28,2),(50,6),(70,None),(90,12),(124,16)):
        if v is None: v=10; vel=77
        wav=rf'{DIR}/t/{PN[:-4]}_{k}_{vel}.wav'; T=4
        p=subprocess.run([rf'{DIR}/play{"32" if MONO else ""}.exe',rf'{DIR}/{PN}',wav,'0.8'],input=f'0 on {k} {vel}\n{T*1000} end\n',text=True,capture_output=True)
        y=np.fromfile(wav,np.int16)[22:].reshape(-1,2)/32768.; x=take(k,v)
        if MONO: x=np.repeat(x[:,[int(np.argmax((take(k,12)[:FS]**2).sum(0)))]],2,1)
        nz=bands(x[-int(.5*FS):]).max(0,keepdims=True)+6; x=x[:len(y)]; y=y[:len(x)]; y=y[:len(x)]
        c=sum(ss.correlate(y[:FS//5+200,c],x[:FS//5,c],'full') for c in (0,1)); lag=int(np.argmax(c))-(FS//5-1); g=np.sqrt((x[:FS]**2).sum()/(y[:FS]**2).sum())
        y=np.roll(y,-lag,0)*g; e=10*np.log10(((x-y)[:FS//2]**2).sum()/(x[:FS//2]**2).sum())
        d=dist(x,y,T=T-.2,nz=np.maximum(nz,db(2/32768*g)+20)); r.append('%3.0f dB %4.1f %4.1f %4.1f'%(e,*d))
    return name(k).ljust(4)+' | '.join(r)+' lag %d %s'%(lag,p.stdout.strip()[:60])
if __name__=='__main__':
    from concurrent.futures import ThreadPoolExecutor,ProcessPoolExecutor
    os.makedirs(rf'{DIR}/t',exist_ok=True)
    print('остаток волны; ошибка спектра 0-.15 .15-.5 .5-4 c; слои 2 6 10(не хранится) 12 16')
    R=[]
    with ProcessPoolExecutor(JOBS) as e:
        for s in e.map(one,KEYS): print(s); R.append([list(map(float,q.replace(' dB','').split()[-4:])) for q in s.split(' lag')[0][4:].split(' | ')])
    R=np.array(R); print('среднее по силам удара (28 50 77 90 124), столбцы как выше'); print(np.round(R.mean(0),1)); print('по регистрам, шесть зон в строке'); print(np.round(R.mean(1).reshape(5,6,4).mean(1),1))
