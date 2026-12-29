# Запись удара в несколько бит на отсчёт (enc.c)
# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
from measure import *
import ctypes
DLL=None
def lpc(x,o=8,ex=.996,fl=1e-6):
    w=x*np.hanning(2*len(x))[len(x):] if 0 else x
    r=np.correlate(w,w,'full')[len(x)-1:len(x)+o] if len(x)<4000 else np.fft.irfft(np.abs(np.fft.rfft(w,2*2**int(np.ceil(np.log2(len(x))))))**2)[:o+1]
    r=r.copy(); r[0]*=1+fl
    a=np.linalg.solve(np.array([[r[abs(i-j)] for j in range(o)] for i in range(o)]),r[1:]); return a*ex**np.arange(1,o+1)
def enc(x,bits,gamma=.7,fl=1e-6):
    global DLL
    if DLL is None: DLL=ctypes.CDLL(rf'{DIR}/enc.dll')
    n=(len(x)+63)//64*64; x=np.pad(x,(0,n-len(x))).astype(np.float32); a=lpc(x.astype(float),fl=fl).astype(np.float32)
    e=ss.lfilter(np.r_[1,-a.astype(float)],1,x); eb=np.sqrt(np.mean(e.reshape(-1,64)**2,1)); top=eb.max()*(1.2 if bits==4 else 2 if bits==3 else 3.2)/2**(bits-2)
    g=np.float32(top*2**-6.5)
    c=np.zeros(n,np.uint8); s=np.zeros(n//64,np.uint8); y=np.zeros(n,np.float32); P=ctypes.c_void_p; f=ctypes.c_float
    DLL.pno_enc(x.ctypes.data_as(P),n,a.ctypes.data_as(P),f(gamma),bits,f(g),c.ctypes.data_as(P),s.ctypes.data_as(P),y.ctypes.data_as(P)); return a,g,c,s,y
def to22(x): # 44100 -> 22050
    h=ss.firwin(255,10700,fs=FS); return ss.fftconvolve(x,h[:,None],'same')[::2]
def up44(y):
    z=np.zeros((2*len(y),y.shape[1])); z[::2]=y; return ss.fftconvolve(z,2*ss.firwin(255,10700,fs=FS)[:,None],'same')
