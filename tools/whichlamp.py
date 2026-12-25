# whichlamp.py LOG VIEWDUMP px,py ... : which lamps light the surface at these pixels (1280x720) of the pick picture? RTX share next to what the game itself would give.
import re,sys,os;from scene import *
LOG,D=sys.argv[1:3];P=[tuple(map(float,a.split(','))) for a in sys.argv[3:]]
S=[]
for d in os.environ.get('DI_DUMPS',D).split(';'):S+=load(d) # more recordings = more walls known
seen=set();T=[]
for h,p in S:
    k=(h[2],)+tuple(p.mean(0).round(0))
    if k in seen or h[2] in(1341,1361,1390,1339,1256):continue
    seen.add(k);T.append(p[:len(p)//3*3].reshape(-1,3,3))
T=np.concatenate(T);A,E1,E2=T[:,0],T[:,1]-T[:,0],T[:,2]-T[:,0]
def ray(o,d):
    q=np.cross(d,E2);det=(E1*q).sum(1);ok=abs(det)>1e-6;f=np.where(ok,1/np.where(ok,det,1),0);s=o-A;u=f*(s*q).sum(1);c=np.cross(s,E1);v=f*(c*d).sum(1);t=f*(E2*c).sum(1)
    k=ok&(u>=0)&(v>=0)&(u+v<=1)&(t>1);i=np.where(k,t,1e18).argmin();return (t[i],np.cross(E1[i],E2[i])) if k[i] else (1e18,None)
cur=None;C=None
for l in open(D+'/draws.txt',errors='replace'):
    m=re.search(r' world=1 ',l)
    if m:cur=1
    elif cur and l.startswith(' c0('):C=np.array([[float(x) for x in q.split()] for q in re.findall(r' c[0-3]\(([^)]*)\)',l)]);break
R=C[[0,1,3],:3];eye=-np.linalg.solve(R,C[[0,1,3],3]);inv=np.linalg.inv(R)
L=[]
for b in open(LOG,errors='replace').read().split('lamps known')[1:]:
    if ' p=(' in b:last=b
for m in re.finditer(r'(spot|point|half)\s+p=\(([^)]*)\) d=\(([^)]*)\) box=\S+ range=(\d+) phi=([\d.]+) col=\(([^)]*)\)',last):L.append((m[1],np.array(m[2].split(),float),np.array(m[3].split(),float),float(m[4]),float(m[5]),np.array(m[6].split(),float)))
for px,py in P:
    d=inv@np.array([px/640-1,1-py/360,1]);d/=np.linalg.norm(d);t,n=ray(eye,d);w=eye+d*t;n=n/np.linalg.norm(n);n=n if n@d<0 else -n
    print('pixel',px,py,'->',w.round(0).tolist(),'normal',n.round(2).tolist());out=[]
    for ty,p,ax,r,phi,c in L:
        v=p-w;s=np.linalg.norm(v);v/=s;cs=n@v
        if cs<=0 or (ty=='spot' and -v@ax<np.cos(phi/2)):continue
        hit,_=ray(w+n*2,v);cap=c/c.max()*min(c.max(),75 if ty=='spot' else 5)
        out.append((float((cap*r*r/s/s*cs).sum()),ty,p.round(0).tolist(),'range %d dist %d'%(r,s),'BLOCKED at %d'%hit if hit<s-12 else 'reaches','colour',c.round(1).tolist()))
    for o in sorted(out,key=lambda o:-o[0])[:7]:print('   %.2f'%o[0],*o[1:])
