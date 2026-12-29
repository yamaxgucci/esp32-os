# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Разбор ноты: гармоники -> 1..3 затухающих моды, общие полюса для всех слоёв и обоих каналов
from lib import *
import lib, sys, pickle
from scipy.optimize import least_squares
LAY=(2,4,6,8,10,12,14,16); BUILD=(2,6,12,16) # слои скачанные и те, что идут в инструмент
def onset(x):
    m=np.abs(x).max(1); return int(np.argmax(m>0.02*m.max()))
_off={}
def offs(k):
    # начало слоя 12 по порогу, остальные совмещены с ним по корреляции
    if (lib.DIR,k) in _off: return _off[lib.DIR,k]
    X={v:load(k,v) for v in LAY}; o={12:max(0,onset(X[12])-44)}; N=int(.35*FS); ref=X[12][o[12]:o[12]+N]; Q={}
    prev=12
    for v in (10,8,6,4,2,14,16):
        if v==14: ref=X[12][o[12]:o[12]+N]
        c0=onset(X[v])-44; W=260; pad=np.pad(X[v],((W,W+N),(0,0))); s=pad[c0:c0+N+2*W] # сдвиг -W..W
        c=sum(ss.correlate(s[:,c],ref[:,c],'valid') for c in (0,1)); e=np.sqrt(np.convolve((s**2).sum(1),np.ones(N),'valid')*(ref**2).sum())
        c=c/e; d=np.abs(np.arange(len(c))-W); i=int(np.argmax(c-d*.0004)); o[v]=c0+i-W; Q[v]=c[i]
        ref=pad[o[v]+W:o[v]+W+N]
    _off[lib.DIR,k]=(o,Q); return _off[lib.DIR,k]
def take(k,v):
    x=load(k,v); o=offs(k)[0][v]; return x[o:] if o>=0 else np.pad(x,((-o,0),(0,0)))
def f0B(k,x):
    s=x[int(.1*FS):int(.1*FS)+2**17].sum(1)+0.3*x[int(.1*FS):int(.1*FS)+2**17,0]; s=np.pad(s*np.hanning(len(s)),(0,2**18-len(s)))
    S=np.abs(np.fft.rfft(s)); df=FS/2**18; g=440*2**((k-69)/12)
    best=None; f0=g; B=1.2e-4*2**(max(0,k-45)/12*1.35)
    def pk(f,w):
        a,b=int((f-w)/df),int((f+w)/df)+1; i=a+np.argmax(S[a:b]); 
        if 0<i<len(S)-1:
            p,q,r=np.log(S[i-1:i+2]+1e-20); i=i+.5*(p-r)/(p-2*q+r+1e-20)
        return i*df,S[int(round(i))]
    N=[];F=[]
    for n in range(1,41):
        f=n*f0*np.sqrt(1+B*n*n)
        if f>9000: break
        fp,a=pk(f,max(4,min(.03*f if n<4 else .012*f,.3*g))); med=np.median(S[int((f-.45*g)/df):int((f+.45*g)/df)+1])
        if a>12*med:
            N.append(n);F.append(fp)
            n_=np.array(N,float);y=(np.array(F)/n_)**2
            if len(N)>=3:
                c=np.polyfit(n_**2,y,1,w=n_); 
                if c[1]>0 and c[0]>0: f0=np.sqrt(c[1]);B=c[0]/c[1]
            elif len(N)==1: f0=fp/np.sqrt(1+B)
    return f0,B
class Spec:
    def __init__(S,Xs):
        S.n=min(map(len,Xs)); X=np.concatenate([x[:S.n] for x in Xs],1); S.P=2**int(np.ceil(np.log2(S.n+FS))); S.F=np.fft.fft(X,S.P,axis=0)
def hetero(S,fc,bw,t0,T):
    P=S.P; df=FS/P; L=int(2.6*FS/bw)|1; c=L//2
    W=int(2**np.ceil(np.log2(4*bw/df))); i0=int(round(fc/df)); i=np.arange(-W//2,W//2); R=W*df
    f=i*df; H=np.zeros(W)      # отклик окна Блэкмана длиной L
    for a,o in ((.42,0),(.25,1),(.25,-1),(.04,2),(.04,-2)): H+=a*np.sinc((f*L/FS)-o)*(1 if o%2==0 else 1)
    H/=.42
    Y=np.fft.ifft(np.fft.ifftshift(S.F[(i0+i)%P]*H[:,None],axes=0),axis=0)*W/P
    a=int(np.ceil(max(t0,c/FS)*R)); b=int((min(T,S.n/FS)-c/FS)*R)
    n=np.arange(a,max(a,b)); return Y[n],n/R,i0*df,R
def esprit(Y,K,dt):
    N=len(Y); M=min(N//2,180)
    H=np.concatenate([np.lib.stride_tricks.sliding_window_view(Y[:,c],M).T for c in range(Y.shape[1])],1)
    U,s,_=np.linalg.svd(H@H.conj().T); U=U[:,:K]
    z=np.linalg.eigvals(np.linalg.lstsq(U[:-1],U[1:],rcond=None)[0]); return np.log(z)/dt
def lsq(p,t,Y,W):
    E=np.exp(np.outer(t,p)); A=np.zeros((len(p),Y.shape[1]),complex)
    for c in range(Y.shape[1]): A[:,c]=np.linalg.lstsq(E*W[:,c:c+1],Y[:,c]*W[:,c],rcond=1e-6)[0]
    return A,E@A
def partial(S,fc,bw,noise,t0=.03,Tmax=9.,Kmax=3):
    Y,t,f1,R=hetero(S,fc,bw,t0,Tmax); N=len(Y)
    if N<8: return None
    nf=np.maximum(np.median(np.abs(Y[-max(4,N//10):]),0),1e-7)
    e=np.abs(Y); k=max(1,int(.05*R)); es=np.sqrt(ss.convolve(np.pad(e**2,((k,k),(0,0)),'edge'),np.ones((2*k+1,1))/(2*k+1),'valid'))
    good=np.where((es>4*nf).any(1))[0]
    if len(good)<8: return None
    n=max(good[-1]+1,12); n=min(n,N); t,Y,es=t[:n],Y[:n],es[:n]
    q=max(1,int(np.ceil(n/360))) # равномерное прореживание для ESPRIT
    W=1/(es**.6*es.max(0)**.4+3*nf); best=None
    for K in range(1,Kmax+1):
        if n//q<6*K: break
        try: p=esprit(Y[::q]*W.mean(0),K,q/R)
        except Exception: break
        lim=np.pi*bw*.9; p=np.clip(p.real,-60,-.05)+1j*np.clip(p.imag,-lim,lim)
        def res(v):
            p=-np.exp(v[:K])+1j*v[K:]; A,M=lsq(p,t,Y,W); r=((Y-M)*W).ravel(); return np.concatenate([r.real,r.imag])
        if K>1 or True:
            s=slice(None)
            o=least_squares(res,np.r_[np.log(-p.real),p.imag],method='trf',max_nfev=12,x_scale=np.r_[np.ones(K)*.3,np.ones(K)*2.])
            p=-np.exp(np.clip(o.x[:K],-4,4.1))+1j*o.x[K:]
        A,M=lsq(p,t,Y,W); err=np.sqrt((np.abs((Y-M)*W)**2).sum()/(np.abs(Y*W)**2).sum())
        # без взаимно гасящихся огромных мод
        if np.abs(A).max()>8*np.abs(Y).max(): 
            if best: break
        if best is None or err<best[0]*.8: best=(err,p,A)
        if err<.03: break
    return best and best+(f1,)
def fit(k,verbose=0):
    raw={v:take(k,v) for v in LAY}; n=min(map(len,raw.values())); n=min(n,int(14*FS))
    f0,B=f0B(k,raw[12]); Xs=[raw[v][:n] for v in BUILD]
    S=[]; Nf=2**16; s=Xs[-1][int(.06*FS):int(.06*FS)+Nf]; w=np.hanning(len(s))[:,None]; sp=np.abs(np.fft.rfft(s*w,2**17,axis=0)).max(1)/w.sum()*2; df=FS/2**17
    top=sp.max(); P=[]; bw0=min(.8*f0,50.)
    n_=1; fs_=[]
    while True:
        f=n_*f0*np.sqrt(1+B*n_*n_)
        if f>min(12000,FS/2-500) or n_>110: break
        a,b=int((f-.25*f0)/df),int((f+.25*f0)/df)+1; i=a+np.argmax(sp[a:b]); 
        if sp[i]>top*10**(-78/20): fs_.append(i*df)
        n_+=1
    # остальные пики (продольные, призрачные)
    sq=sp.copy()
    for f in fs_: sq[max(0,int((f-bw0*.5)/df)):int((f+bw0*.5)/df)+1]=0
    sq[:int(20/df)]=0; ex=[]
    for _ in range(24):
        i=int(np.argmax(sq)); 
        if sq[i]<top*10**(-52/20) or i*df>9000: break
        ex.append(i*df); sq[max(0,int(i-bw0*.6/df)):int(i+bw0*.6/df)+1]=0
    out=[]; SP=Spec(Xs)
    for f,kind in [(f,0) for f in fs_]+[(f,1) for f in ex]:
        r=partial(SP,f,bw0 if kind==0 else bw0*.6,0,Tmax=n/FS-.1)
        if r is None: continue
        err,p,A,f1=r
        # огибающая -> вещественный сигнал: x=2Re(A e^{(p+jw)t}); храним удвоенные
        out.append(dict(f=f,ext=kind,err=err,p=p+2j*np.pi*f1,A=2*A.reshape(len(p),len(BUILD),2)))
    # второй проход: что осталось поздно (последействие, резонанс корпуса и верхних струн)
    for a_,b_ in ((.12,.55),(.5,2.2)):
        if n<(b_+.3)*FS: continue
        m_=dict(parts=out); Rs=[X-synth(m_,i,n) for i,X in enumerate(Xs)]; SR=Spec(Rs)
        i0,i1=int(a_*FS),int(b_*FS); w=np.hanning(i1-i0)[:,None]
        g=lambda x:np.abs(np.fft.rfft(x*w,2**18,axis=0)).max(1)/w.sum()*2
        sr=g(Rs[2][i0:i1]); st=g(Xs[2][i0:i1]); nz=g(Xs[2][-(i1-i0):]); df=FS/2**18; bw=max(8,min(bw0*.6,30)); top=st.max()
        sr[:int(20/df)]=0; sr[int(10000/df):]=0
        for _ in range(20):
            i=int(np.argmax(sr)); lo=nz[max(0,i-200):i+200].max()
            if sr[i]<top*10**(-46/20): break
            if sr[i]>2.5*lo:
                r=partial(SR,i*df,bw,0,t0=a_*.5,Tmax=n/FS-.1,Kmax=2)
                if r: err,p,A,f1=r; out.append(dict(f=i*df,ext=2,err=err,p=p+2j*np.pi*f1,A=2*A.reshape(len(p),len(BUILD),2)))
            sr[max(0,int(i-bw*.6/df)):int(i+bw*.6/df)+1]=0
    return dict(k=k,f0=f0,B=B,parts=out,n=n)
def synth(m,li,n):
    y=np.zeros((n,2)); t=np.arange(n)/FS
    for q in m['parts']:
        for j,p in enumerate(q['p']):
            nn=min(n,int(np.log(1e6)/-p.real*FS)+1)
            e=np.exp(p*t[:nn]); y[:nn]+=(e[:,None]*q['A'][j,li][None]).real
    return y
if __name__=='__main__':
    from concurrent.futures import ProcessPoolExecutor
    ks=[int(a) for a in sys.argv[1:]] or KEYS
    with ProcessPoolExecutor(min(JOBS,len(ks))) as e:
        for m in e.map(fit,ks,chunksize=1):
            pickle.dump(m,open(rf'{DIR}/m{m["k"]}.pkl','wb'))
            P=m['parts']; x=take(m['k'],12)[:m['n']]; y=synth(m,2,m['n'])
            r=[]
            for t in (.05,.1,.2,.4,1,2,4):
                a=int(t*FS); s=slice(a,a+int(.1*FS)); r.append('%4.0f'%(10*np.log10(((x[s]-y[s])**2).sum()/(x[s]**2).sum()+1e-9)))
            print(name(m['k']).ljust(3),'corr',' '.join('%d:%.2f'%q for q in sorted(offs(m['k'])[1].items())),'f0 %.2f B %.1e'%(m['f0'],m['B']),'parts',sum(q['ext']==0 for q in P),'+',sum(q['ext']>0 for q in P),'modes',sum(len(q['p']) for q in P),'err med %.2f'%np.median([q['err'] for q in P]),'resid dB@.05-4s',' '.join(r),flush=True)
