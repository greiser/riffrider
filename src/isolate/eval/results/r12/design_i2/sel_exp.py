import sys,os,json,numpy as np,shutil,zlib
sys.path.insert(0,r"C:/dev/git/riffrider-wt/iso-refine/src/isolate/eval")
sys.path.insert(0,r"C:/dev/tmp-r12i2")
import range_study as rs
from cqr import *
EXE=r"C:/dev/git/riffrider-wt/iso-refine/build/riffrider.exe"
st=sys.argv[1]; part=sys.argv[2]; out=sys.argv[3]
k,n=(int(x) for x in part.split("/"))
X,t,kk,s,it=rows_of(R+"range_rows_dev.json",("random","player"))
M=Model(X,t,s)
work=r"C:/dev/tmp-r12i2/w_%s_%d"%(st,k)
app=rs.App(EXE,work)
items=rs.dev_items(work,lambda i:i%n==k) if st=="dev" else rs.eval_items(work,lambda i:i%n==k)
res=[]
G=2**(2/12)
for item in items:
    fj=os.path.join(item.dir,"feat.json")
    app.run(["--load",item.mix_path,"--loop","0:25","--window","1600x900","--isolate-panel","open","--isolate-map","--isolate-box-features","%s=%s"%(r"C:/dev/tmp-r12i2/cand.txt",fj)])
    F=json.load(open(fj));os.remove(fj)
    B=[b for b in F["boxes"] if b["ok"]]
    Xc=np.array([b["f"] for b in B]);box=np.array([b["box"] for b in B]);del F,B
    lo,hi=M.range(Xc);lo=np.floor(lo);hi=np.ceil(hi);w=hi-lo
    ok=(w<=14)&(Xc[:,1]>=-7.5)&(Xc[:,5]>=-14)
    idx=np.where(ok)[0]
    order=idx[np.lexsort((-Xc[idx,0],w[idx],-lo[idx]))]
    chosen=[]
    for i in order:
        l,h,pl,ph=box[i]
        good=True
        for j in chosen:
            L,H,PL,PH=box[j]
            fs=l>=H*G*0.9999 or h*G<=L*1.0001
            ps=pl>=PH+0.16-1e-9 or ph<=PL-0.16+1e-9
            if not fs and not ps: good=False;break
        if good: chosen.append(i)
        if len(chosen)>=8: break
    bx=[("sel%d"%r,)+tuple(box[i]) for r,i in enumerate(chosen)]
    # current default (spot 1)
    bx+= [b for b in rs.spots_and_default(app,item) if b[0]=="default"]
    tg=rs.true_gains(app,item,bx)
    for b,(g,kp) in zip(bx,tg):
        row={"item":item.name,"kind":b[0],"box":list(b[1:]),"trueGain":g,"trueKeep":kp}
        if b[0].startswith("sel"):
            i=chosen[int(b[0][3:])];row.update(f=list(Xc[i]),lo=lo[i],hi=hi[i])
        res.append(row)
    s1=[r for r in res if r["item"]==item.name and r["kind"]=="sel0"][0]
    print("%-45s sel0 %s true %+.2f range %d..%d est %+.2f | nOK %d"%(item.name[:45],["%.3g"%x for x in s1["box"]],s1["trueGain"],s1["lo"],s1["hi"],s1["f"][0],len(idx)),flush=True)
    shutil.rmtree(item.dir,ignore_errors=True)
json.dump(res,open(out,"w"),indent=0)
