# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Собирает файл инструмента .PNO из m*.pkl и записей
from codec import *
import struct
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
def split(q,p,A,Ta):
    # моды одной гармоники дальше 2.5 Гц друг от друга - разные тоны
    o=np.argsort(p.imag); g=[[o[0]]]
    for j in o[1:]:
        if p[j].imag-p[g[-1][0]].imag>2*np.pi*2.5: g.append([j])
        else: g[-1].append(j)
    return g
def zone(a):
    k,opt=a; m=pickle.load(open(rf'{DIR}/m{k}.pkl','rb')); m=prune(m,attack_len(k),opt.get('off',22)); Ta=attack_len(k); start=int(Ta*22050); ln=start+2*210+16
    mono=opt['bs']==0; T=[]; Q=[]; X={v:take(k,v) for v in LAY}
    E=np.array([np.sqrt((X[v][:FS]**2).sum()) for v in BUILD]); 
    ch=None
    if mono: # один канал, где энергия больше
        ch=int(np.argmax((X[12][:FS]**2).sum(0))); gc=np.sqrt((X[12][:FS]**2).sum()/2/(X[12][:FS,ch]**2).sum())
    for q in sorted(m['parts'],key=lambda q:q['f']):
        p=q['p']; A=q['A']*np.exp(p*start/22050)[:,None,None]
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
def pack(out,opt):
    from concurrent.futures import ProcessPoolExecutor
    with ProcessPoolExecutor(30) as e: Z=list(e.map(zone,[(k,opt) for k in KEYS]))
    nt=sum(len(z['T']) for z in Z); nm=sum(len(z['Q'])//4 for z in Z); H=[0x314F4E50,0,len(Z),nt,nm,0]; HW=6+4+2; ZW=6+4+4
    base=HW+ZW*len(Z)+2*nt+4*nm; zz=[];tt=[];mm=[];hh=[]; a=b=0
    for z in Z:
        off=[]
        for h in z['H']: off.append(base); base+=len(h); hh.append(h)
        zz.append(np.concatenate([np.array([z['k'],a,len(z['T']),b,z['start'],z['len']],np.uint32),z['E'].astype(np.float32).view(np.uint32),np.array(off,np.uint32)]))
        a+=len(z['T']); b+=len(z['Q'])//4
        for f,n in z['T']: tt.append(np.array([f],np.float32).view(np.uint32)); tt.append(np.array([n],np.uint32))
        mm.append(np.array(z['Q'],np.uint32))
    body=np.concatenate([np.array([opt['bm']|opt['bs']<<8,0],np.uint32)]+zz+tt+mm+hh)
    hv=np.array(VEL,np.float32).view(np.uint32); H[1]=base; s=0
    for w in body[2:].tolist(): s=((s<<1|s>>31)&0xFFFFFFFF)^w
    H[5]=s; np.concatenate([np.array(H,np.uint32),hv,body]).tofile(out); print(out,base*4,'bytes; tones',nt,'modes',nm,'recordings',sum(map(len,hh))*4,[ (name(z['k']),len(z['T']),len(z['Q'])//4) for z in Z[::4]])
if __name__=='__main__':
    pack(rf'{DIR}/piano.pno',dict(bm=3,bs=3))
    pack(rf'{DIR}/piano32.pno',dict(bm=2,bs=0,off=18))
