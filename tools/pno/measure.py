# Мера различия двух звуков и отбор слышимых гармоник
# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
from fit import *
def erb(f): return 21.4*np.log10(1+.00437*f)
NF=2048; _f=np.fft.rfftfreq(NF,1/FS); _e=erb(_f); NB=40; _E=np.linspace(erb(40),erb(14000),NB+1)
_M=np.array([(( _e>=_E[i])&(_e<_E[i+1])) for i in range(NB)],float)
_M=np.array([m if m.sum() else (np.abs(_e-(_E[i]+_E[i+1])/2)<.6).astype(float) for i,m in enumerate(_M)])
def bands(x,hop=1024):
    n=(len(x)-NF)//hop; w=np.hanning(NF)[:,None]; o=[]
    for i in range(n): S=np.abs(np.fft.rfft(x[i*hop:i*hop+NF]*w,axis=0))**2; o.append(_M@S)
    return 10*np.log10(np.array(o)+1e-9) # t,b,ch
def dist(a,b,T=4.,nz=None):
    A,B=bands(a[:int(T*FS)]),bands(b[:int(T*FS)]); n=min(len(A),len(B)); A,B=A[:n],B[:n]
    ref=np.maximum(A.max((1,2),keepdims=True)-40,A.max()-75)
    if nz is not None: ref=np.maximum(ref,nz)
    m=(A>ref)|(B>ref)
    d=np.abs(np.maximum(A,ref)-np.maximum(B,ref)); return [ (d[s][m[s]].mean() if m[s].any() else 0) for s in (slice(0,6),slice(6,22),slice(22,None))]
def prune(m,Ta,off=22):
    # какие гармоники слышны в самом громком слое (или в тихом), на Ta и позже
    P=m['parts']; keep=np.zeros(len(P),bool); f=np.array([q['f'] for q in P]); z=erb(f)
    for li in range(4):
        for t in (Ta,.4,1.2,3.):
            L=np.array([10*np.log10((np.abs(np.exp(q['p']*t)[:,None]*q['A'][:,li])**2).sum()+1e-14) for q in P])
            dz=z[:,None]-z[None]; sp=np.where(dz>0,-10*dz,27*dz); np.fill_diagonal(sp,-200)
            thr=10*np.log10((10**((L[None]+sp-off*.5)/10)).sum(1)) ; full=L.max()
            keep|=(L>thr-off*.2)&(L>full-60)&(L>-88)
    return dict(m,parts=[q for q,k_ in zip(P,keep) if k_])
def attack_len(k): return float(np.interp(k,[21,45,69,90,108],[.11,.10,.13,.28,.36]))
def hyb(x,y,Ta,H=512):
    # перекрёстный переход от записи к модели шириной H*2
    n=min(len(x),len(y)); a=int(Ta*FS); g=np.clip((np.arange(n)-a)/(2*H)+.5,0,1); g=.5-.5*np.cos(np.pi*g); return x[:n]*(1-g)[:,None]+y[:n]*g[:,None]
