# Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
import os
os.environ.setdefault('OPENBLAS_NUM_THREADS','1') # процессов и так много
import numpy as np, scipy.signal as ss, re, glob
JOBS=int(os.environ.get('PNO_JOBS',os.cpu_count()//2 or 1))
DIR=os.environ.get('PNO_DIR','.') # папка с записями: f32/*.f32, m*.pkl, t/
FS=44100; NN='C C# D D# E F F# G G# A A# B'.split()
def midi(n): m=re.match(r'([A-G]#?)(\d)',n); return NN.index(m[1])+12*(int(m[2])+1)
def name(k): return NN[k%12]+str(k//12-1)
KEYS=[21+3*i for i in range(30)]
def use(d): # дальше читается рояль из этой папки
    global DIR; DIR=d
def load(k,v): return np.fromfile(rf'{DIR}/f32/{name(k)}v{v}.f32',np.float32).reshape(-1,2).astype(float)
def db(x): return 20*np.log10(np.maximum(np.abs(x),1e-12))
