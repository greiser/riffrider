"""Lead/rhythm stand-in test (dev only): split our guitar stem into center and sides by inter-channel coherence
and score each part's bleed (README.md, "Lead / rhythm"). Per track: L/R correlation of the true guitar, then
C<k>/S<k>: bleed / recall (dB) of the center and side parts for coherence exponent k.

    python guitar_split_lab.py [our guitar-set output dir]
"""
import sys, pathlib, numpy as np
sys.path.insert(0, r"C:\dev\deps\riffmaster\bar\stems"); import score
from bleed_lab import rd, STEMS, MEDIA, stft, istft
from concurrent.futures import ProcessPoolExecutor
EST = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path("C:/dev/deps/riffmaster/_eval/native_std/guitar")
def split(g, k):
    n=g.shape[0]; G=stft(g,4096,1024); L,R=G[0],G[1]
    psi=2*np.abs(L*R.conj())/(np.abs(L)**2+np.abs(R)**2+1e-12)   # 1 = identical (center)
    mc=psi**k
    C=istft(G*mc[None],n,4096,1024); S=g-C
    return C,S
def one(td):
    refs={k:rd(td/f"{k}.wav") for k in STEMS if (td/f"{k}.wav").exists()}
    g=rd(EST/td.name/"guitar.wav"); n=min(g.shape[0],*(v.shape[0] for v in refs.values()))
    refs={k:v[:n] for k,v in refs.items()}; g=g[:n]
    pres={k:v for k,v in refs.items() if score.rms_db(v)>score.SILENT_DB}
    tg=float(np.sum(np.abs(score.stft(refs["guitar"]))**2))
    # how panned is the true guitar
    gl,gr=refs["guitar"][:,0],refs["guitar"][:,1]
    corr=np.sum(gl*gr)/np.sqrt(np.sum(gl**2)*np.sum(gr**2)+1e-12)
    out={"corr":corr,"bal":10*np.log10((np.sum(gl**2)+1e-9)/(np.sum(gr**2)+1e-9))}
    for k in (1,4,16):
        C,S=split(g,k)
        for nm,x in (("C",C),("S",S)):
            e,_,_=score.decompose(x,pres); t=e["guitar"]
            out[f"{nm}{k}"]=(score.db(sum(v for kk,v in e.items() if kk!="guitar"),t), score.db(t,tg))
    return td.name,out
if __name__=="__main__":
    tr=sorted(p for p in MEDIA.iterdir() if p.is_dir())
    with ProcessPoolExecutor(13) as ex: res=list(ex.map(one,tr))
    for nm,o in res:
        print(nm[:26].ljust(27), f"corr {o['corr']:5.2f} bal {o['bal']:5.1f} |", " ".join(f"{k}:{o[k][0]:6.1f}/{o[k][1]:5.1f}" for k in o if k not in('corr','bal')))
