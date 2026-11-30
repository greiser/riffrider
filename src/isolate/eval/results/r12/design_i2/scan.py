import json,numpy as np, warnings,sys
warnings.filterwarnings("ignore")
from sklearn.linear_model import QuantileRegressor as Q
R="C:/dev/git/riffrider-wt/iso-refine/src/isolate/eval/results/r12/"
def arr(p,kinds):
    D=json.load(open(p));rows=[r for r in D["rows"] if r["fok"] and r["kind"] in kinds]
    return np.array([r["f"] for r in rows]),np.array([r["trueGain"] for r in rows]),np.array([r["kind"] for r in rows]),np.array([r["item"].split(" @")[0] for r in rows])
Xd,td,kd,sd=arr(R+"range_rows_dev.json",("random","player"))
Xe,te,ke,se=arr(R+"range_rows_eval.json",("random","player"))
base=[i for i in range(21) if i not in (17,18,6)]
def tf(X,mode,fmin,fmax):
    Z=np.clip(X,fmin,fmax)
    cols=[Z[:,i] for i in base]
    if mode>=1: cols+= [np.abs(Z[:,19]),np.maximum(Z[:,0],0),np.maximum(-Z[:,20]-30,0)]
    if mode>=2: cols+= [Z[:,7]*Z[:,8],Z[:,14]*Z[:,16]/10,Z[:,1]*Z[:,5]/40]
    return np.stack(cols,1)
for mode in (0,1,2):
  for alpha in (0.1,0.2,0.3):
    fmin,fmax=Xd.min(0),Xd.max(0)
    Zd=tf(Xd,mode,fmin,fmax);mu,sg=Zd.mean(0),Zd.std(0)+1e-9;Nd=(Zd-mu)/sg;Ne=(tf(Xe,mode,fmin,fmax)-mu)/sg
    ed=td-Xd[:,0];ee=te-Xe[:,0]
    fit=lambda N,e,q:Q(quantile=q,alpha=0.002,solver="highs").fit(N,e)
    lo=np.zeros(len(ed));hi=np.zeros(len(ed))
    for s in sorted(set(sd)):
        tr=sd!=s;t_=sd==s
        lo[t_]=fit(Nd[tr],ed[tr],alpha/2).predict(Nd[t_]);hi[t_]=fit(Nd[tr],ed[tr],1-alpha/2).predict(Nd[t_])
    sc=np.maximum(lo-ed,ed-hi)
    ql=fit(Nd,ed,alpha/2);qh=fit(Nd,ed,1-alpha/2);lE=ql.predict(Ne);hE=qh.predict(Ne)
    for tgt in (0.88,0.90,0.92):
        adj=np.quantile(sc,tgt)
        L=np.floor(Xd[:,0]+lo-adj);H=np.ceil(Xd[:,0]+hi+adj);w=H-L;sh=w<=14;ins=(td>=L)&(td<=H)
        d="dev shown %.2f cov %.3f medw %.1f"%(sh.mean(),ins[sh].mean(),np.median(w[sh]))
        L=np.floor(Xe[:,0]+lE-adj);H=np.ceil(Xe[:,0]+hE+adj);w=H-L;sh=w<=14;ins=(te>=L)&(te<=H)
        r=ke=="random"
        print("mode %d a %.1f tgt %.2f | %s | eval shown %.2f cov %.3f medw %.1f random cov %.3f medw %.1f"%(mode,alpha,tgt,d,sh.mean(),ins[sh].mean(),np.median(w[sh]),ins[sh&r].mean(),np.median(w[sh&r])),flush=True)
