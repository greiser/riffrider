import json,numpy as np, warnings
warnings.filterwarnings("ignore")
from sklearn.linear_model import QuantileRegressor as Q
R="C:/dev/git/riffrider-wt/iso-refine/src/isolate/eval/results/r12/"
USE=[i for i in range(21) if i not in (17,18,6)]
def rows_of(path,kinds):
    D=json.load(open(path))
    rows=[r for r in D["rows"] if r["fok"] and r["kind"] in kinds]
    X=np.array([r["f"] for r in rows]);t=np.array([r["trueGain"] for r in rows]);k=np.array([r["kind"] for r in rows])
    s=np.array([r["item"].split(" @")[0] for r in rows]); it=np.array([r["item"] for r in rows])
    return X,t,k,s,it
class Model:
    def __init__(s,X,t,song,alpha=0.2,target=0.90,lam=0.002):
        s.fmin=X.min(0);s.fmax=X.max(0)
        Z=np.clip(X,s.fmin,s.fmax)[:,USE];s.mu=Z.mean(0);s.sg=Z.std(0)+1e-9
        N=s.N(X);e=t-X[:,0]
        fit=lambda Nx,ex,q: Q(quantile=q,alpha=lam,solver="highs").fit(Nx,ex)
        lo=np.zeros(len(e));hi=np.zeros(len(e))
        for ss in sorted(set(song)):
            tr=song!=ss;te=song==ss
            lo[te]=fit(N[tr],e[tr],alpha/2).predict(N[te]);hi[te]=fit(N[tr],e[tr],1-alpha/2).predict(N[te])
        s.sc=np.maximum(lo-e,e-hi);s.adj=float(np.quantile(s.sc,target))
        s.ql=fit(N,e,alpha/2);s.qh=fit(N,e,1-alpha/2)
        s.oos=(lo,hi)
    def N(s,X): return (np.clip(X,s.fmin,s.fmax)[:,USE]-s.mu)/s.sg
    def range(s,X,extra=0.0):
        N=s.N(X)
        lo=X[:,0]+s.ql.predict(N)-s.adj-extra; hi=X[:,0]+s.qh.predict(N)+s.adj+extra
        return lo,hi
    def coefs(s):
        # raw-feature linear form: center terms
        out={}
        for nm,q in (("lo",s.ql),("hi",s.qh)):
            w=np.zeros(21);w[USE]=q.coef_/s.sg; b=q.intercept_-np.sum(q.coef_*s.mu/s.sg)
            out[nm]=(b,w)
        return out
