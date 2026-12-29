# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Собирает файл инструмента .PNO из m*.pkl и записей
from codec import *
import lib, struct
def words(b): return np.frombuffer(b,np.uint32)
class Bits:
    def __init__(s): s.v=[]; s.n=[]
    def put(s,v,n): s.v.append(v); s.n.append(n)
    def out(s):
        r=0;k=0;o=[]
        for v,n in zip(s.v,s.n):
            r|=int(v)<<k; k+=n
            while k>=32: o.append(r&0xFFFFFFFF); r>>=32; k-=32
        o+= [r&0xFFFFFFFF,0]; return np.array(o,np.uint32)
VEL=(28,50,90,124)
KEYS2=KEYS[:16] # другие рояли: до F#4, выше играет первый
EDGE=np.array([.5,1.5,2.5,3.5,4.5,5.5,7.5,10.5,15,21,30,42,60,85,120,170,240]); HALF=np.arange(16); MID=np.log2(np.sqrt(EDGE[1:]*EDGE[:-1])); MID[:5]=np.log2([1,2,3,4,5]) # полосы: по одной гармонике, выше - по пол-октавы
def hz(k): return 440*2**((k-69)/12)
def shape(a): # спектр ноты по полосам, дБ, без общей громкости
    d,k=a; lib.use(d); r=[]
    for v in (6,12):
        x=take(k,v)[:int(.6*FS)]; X=(np.abs(np.fft.rfft(x*np.hanning(2*len(x))[len(x):,None],axis=0))**2).sum(1); f=np.fft.rfftfreq(len(x),1/FS)
        r.append([10*np.log10(X[(f>=hz(k)*EDGE[j])&(f<hz(k)*EDGE[j+1])].sum()+1e-9) if hz(k)*2**MID[j]<9500 else np.nan for j in HALF])
    r=np.mean(r,0); return r-np.log10(np.nansum(10**(r/10)))*10
def tilt(k,c): # поправка по частотам: c - дБ в полосах
    return lambda f: 10**(np.interp(np.log2(np.maximum(f,1)/hz(k)),MID,c)/20)
def color(x,g):
    n=len(x)+FS//2; return np.fft.irfft(np.fft.rfft(x,n,axis=0)*g(np.fft.rfftfreq(n,1/FS))[:,None],n,axis=0)[:len(x)]
def loudness(a): # громкость ноты, дБ: энергия первых .4 с с весом K (ITU-R BS.1770: полка +4 дБ от 1.7 кГц, срез ниже 38 Гц)
    d,k,c,g=a; lib.use(d) # g: сколько прибавить каждому слою, дБ
    def kw(x):
        w=2*np.pi*np.array([1681.97,38.135])/FS; K=np.tan(w[0]/2); V=10**(3.99984/20); Q=.7071752; a0=1+K/Q+K*K; Vb=V**.4996667
        x=ss.lfilter([(V+Vb*K/Q+K*K)/a0,2*(K*K-V)/a0,(V-Vb*K/Q+K*K)/a0],[1,2*(K*K-1)/a0,(1-K/Q+K*K)/a0],x,axis=0)
        K=np.tan(w[1]/2); Q=.5003270; a0=1+K/Q+K*K; return ss.lfilter([1,-2,1],[1,2*(K*K-1)/a0,(1-K/Q+K*K)/a0],x,axis=0)
    return np.mean([10*np.log10((kw(color(take(k,v)[:int(.4*FS)],tilt(k,c)))**2).mean())+g[BUILD.index(v)] for v in (6,12)])
def layers(a): # громкость слоёв, дБ
    d,k=a; lib.use(d); return [10*np.log10((take(k,v)[:FS]**2).sum()) for v in BUILD]
def even(e): # ровная клавиатура: тембр и громкость каждой ноты - к гладкому ходу по соседям, тембр не больше 8 дБ, громкость не больше 5
    x=np.arange(len(KEYS)); S=np.array(list(e.map(shape,[(DIR,k) for k in KEYS]))); C=np.zeros_like(S)
    for j in HALF:
        ok=np.where(~np.isnan(S[:,j]))[0]
        for i in ok:
            w=np.maximum(1-(np.abs(x[ok]-i)/4)**3,0)**1.5
            if (w>0).sum()>2: C[i,j]=np.clip(np.polyfit(x[ok]-i,S[ok,j],1,w=np.sqrt(w))[-1]-S[i,j],-8,8)
    L=np.array(list(e.map(loudness,[(DIR,k,c,[0]*4) for k,c in zip(KEYS,C)]))); u=(np.array(KEYS)-64.5)/43.5; w=np.ones(len(L))
    for _ in range(5): c=np.polyfit(u,L,4,w=w); d=np.polyval(c,u)-L; w=1/np.maximum(np.abs(d),1)
    g=np.clip(d,-5,5); print('поправки громкости, дБ:',' '.join('%.1f'%a for a in g),'; тембра в среднем %.1f, наибольшая %.1f'%(np.abs(C[~np.isnan(S)]).mean(),np.abs(C).max()))
    return {k:C[i]+g[i] for i,k in enumerate(KEYS)},S+C,L+g
def beside(e,D2,S0,L0): # другой рояль: внизу его собственный тембр, к верхней своей ноте - тембр первого; громкость слоёв везде как у первого
    n=len(KEYS2); d=[(D2,k) for k in KEYS2]; x=np.arange(n)
    E0=np.array(list(e.map(layers,[(DIR,k) for k in KEYS2]))); E=np.array(list(e.map(layers,d))); S=np.array(list(e.map(shape,d)))
    P=lambda Y: np.array([np.polyval(np.polyfit(x,y,3),x) for y in Y.T]).T
    G=P(E0)-E; G-=G.mean(1)[:,None]; C=np.zeros_like(S)
    for i,k in enumerate(KEYS2):
        ok=~np.isnan(S[i]); w=np.clip((k-51)/18,0,1); C[i,ok]=np.clip(w*(S0[i]-S[i])[ok],-9,9)
    L=np.array(list(e.map(loudness,[(D2,k,C[i],G[i]) for i,k in enumerate(KEYS2)]))); g=L0[:n]-L
    print(os.path.basename(D2)+': громкость, дБ:',' '.join('%.1f'%a for a in g),'; слои:',' '.join('%.0f'%a for a in np.ptp(G,axis=1)))
    return {k:C[i]+g[i] for i,k in enumerate(KEYS2)},{k:G[i] for i,k in enumerate(KEYS2)}
def split(q,p,A,Ta):
    # моды одной гармоники дальше 2.5 Гц друг от друга - разные тоны
    o=np.argsort(p.imag); g=[[o[0]]]
    for j in o[1:]:
        if p[j].imag-p[g[-1][0]].imag>2*np.pi*2.5: g.append([j])
        else: g[-1].append(j)
    return g
def zone(a):
    d,k,opt=a; lib.use(d); gl=10**(np.array(opt['gain'][d][k])/20) if d!=DIR else np.ones(4); m=pickle.load(open(rf'{d}/m{k}.pkl','rb')); m=prune(m,attack_len(k),opt.get('off',22)); Ta=attack_len(k); start=int(Ta*22050); ln=start+2*210+16
    mono=opt['bs']==0; T=[]; Q=[]; ev=tilt(k,opt['even'][d][k]); X={v:color(take(k,v),ev)*gl[i] for i,v in enumerate(BUILD)}
    E=np.array([np.sqrt((X[v][:FS]**2).sum()) for v in BUILD]); 
    ch=None
    if mono: # один канал, где энергия больше
        ch=int(np.argmax((X[12][:FS]**2).sum(0))); gc=np.sqrt((X[12][:FS]**2).sum()/2/(X[12][:FS,ch]**2).sum())
    for q in sorted(m['parts'],key=lambda q:q['f']):
        p=q['p']; A=q['A']*ev(p.imag/2/np.pi)[:,None,None]*np.exp(p*start/22050)[:,None,None]*gl[None,:,None]
        if mono: A=A[:,:,ch:ch+1]*gc
        for g in split(q,p,A,Ta):
            f=float(np.average(p[g].imag,weights=np.abs(A[g]).sum((1,2))+1e-12)/2/np.pi)
            if f>9900 or f<20: continue
            M=[]
            for j in g:
                U,s,V=np.linalg.svd(A[j],full_matrices=False); a=U[:,0]*s[0]; side=V[0]
                t=np.exp(-1j*np.angle(side[np.argmax(np.abs(side))])); side=side*t; a=a/t
                if np.abs(a).max()<2e-5: continue
                sc=np.array([side[0].real,side[0].imag]+([side[1].real,side[1].imag] if not mono else [side[0].real,side[0].imag]))
                sb=np.round(sc/np.abs(sc).max()*127).astype(int); a=a*np.abs(sc).max()
                lv=np.clip(np.round(-db(a)/(3/16)),0,511).astype(int); ph=np.round(np.angle(a)/2/np.pi*128).astype(int)&127
                w=[(l<<7|h)&0xFFFF for l,h in zip(lv,ph)]
                df=int(np.clip(np.round((p[j].imag/2/np.pi-f)*256),-32768,32767)); dc=int(np.clip(np.round(np.log2(-p[j].real)*2048+16384),0,65535))
                M+= [df&0xFFFF|dc<<16, sum((int(b)&255)<<(8*i) for i,b in enumerate(sb)), w[0]|w[1]<<16, w[2]|w[3]<<16]
            if M: T.append((f,len(M)//4)); Q+=M
    o=np.argsort([t[0] for t in T],kind='stable'); c=np.cumsum([0]+[t[1]*4 for t in T]); Q=[w for i in o for w in Q[c[i]:c[i+1]]]; T=[T[i] for i in o]
    H=[]
    hp=ss.butter(2,25 if k<84 else 50,'hp',fs=FS,output='sos')
    for v in BUILD:
        s=to22(ss.sosfilt(hp,X[v][:int(1.2*FS)],axis=0))[:ln]
        C=[s[:,ch]*gc] if mono else [s.mean(1),(s[:,0]-s[:,1])/2]
        r=[enc(c,b,.85,1e-6 if k<96 else 1e-3 if k<106 else 1e-2) for c,b in zip(C,(opt['bm'],opt['bs']))]; b=Bits(); hd=[]
        for a,g,*_ in r: hd+=list(a)+[g]
        for i in range(0,len(r[0][2]),64):
            for x in r: b.put(x[3][i//64],4)
            for j in range(64):
                for x,n in zip(r,(opt['bm'],opt['bs'])): b.put(x[2][i+j],n)
        H.append(np.concatenate([np.array(hd,np.float32).view(np.uint32),b.out()]))
    return dict(k=k,T=T,Q=Q,H=H,start=start,len=len(r[0][2]),E=E/E.max())
def pack(out,opt,others=('headroom',)):
    from concurrent.futures import ProcessPoolExecutor
    with ProcessPoolExecutor(JOBS) as e: ev,S,L=even(e); O=[os.path.join(DIR,o) for o in others]; B={o:beside(e,o,S,L) for o in O}; opt=dict(opt,even={DIR:ev,**{o:B[o][0] for o in O}},gain={o:B[o][1] for o in O}); Z=list(e.map(zone,[(DIR,k,opt) for k in KEYS]+[(o,k,opt) for o in O for k in KEYS2]))
    nt=sum(len(z['T']) for z in Z); nm=sum(len(z['Q'])//4 for z in Z); H=[0x314F4E50,0,len(Z),nt,nm,0]; HW=6+4+2; ZW=6+4+4
    base=HW+ZW*len(Z)+2*nt+4*nm; zz=[];tt=[];mm=[];hh=[]; a=b=0
    for z in Z:
        off=[]
        for h in z['H']: off.append(base); base+=len(h); hh.append(h)
        zz.append(np.concatenate([np.array([z['k'],a,len(z['T']),b,z['start'],z['len']],np.uint32),z['E'].astype(np.float32).view(np.uint32),np.array(off,np.uint32)]))
        a+=len(z['T']); b+=len(z['Q'])//4
        for f,n in z['T']: tt.append(np.array([f],np.float32).view(np.uint32)); tt.append(np.array([n],np.uint32))
        mm.append(np.array(z['Q'],np.uint32))
    body=np.concatenate([np.array([opt['bm']|opt['bs']<<8,len(KEYS)],np.uint32)]+zz+tt+mm+hh)
    hv=np.array(VEL,np.float32).view(np.uint32); H[1]=base; s=0
    for w in body[2:].tolist(): s=((s<<1|s>>31)&0xFFFFFFFF)^w
    H[5]=s; np.concatenate([np.array(H,np.uint32),hv,body]).tofile(out); print(out,base*4,'bytes; tones',nt,'modes',nm,'recordings',sum(map(len,hh))*4,[ (name(z['k']),len(z['T']),len(z['Q'])//4) for z in Z[::4]])
if __name__=='__main__':
    pack(rf'{DIR}/piano.pno',dict(bm=3,bs=3))
    pack(rf'{DIR}/piano32.pno',dict(bm=2,bs=0,off=18))
    if os.path.exists(rf'{DIR}/splendid/m66.pkl'): # только для себя: см. get2.py
        pack(rf'{DIR}/piano-all.pno',dict(bm=3,bs=3),('headroom','splendid'))
