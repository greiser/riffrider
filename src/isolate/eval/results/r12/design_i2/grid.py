import numpy as np,sys
lo_m=28.0; hi_m=69+12*np.log2(11000/440.)
out=[]
step=float(sys.argv[1]); pstep=int(sys.argv[2])
i=0
mids=np.arange(lo_m,hi_m,step)
for a in mids:
    for w in np.arange(3,36.01,step):
        b=a+w
        if b>hi_m: break
        lo=440*2**((a-69)/12);hi=440*2**((b-69)/12)
        for qa in range(0,51,pstep):
            for qc in range(qa+6,51,pstep):
                out.append("%.4f %.4f %.4f %.4f\n"%(lo,hi,qa*2/50-1,qc*2/50-1))
open(sys.argv[3],"w").write("".join(out));print(len(out))
