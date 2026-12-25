"""pick.py DUMP: draw every recorded world object from the recording's own camera; writes flick/pick_DUMP.png (colour per object) and .npy (draw numbers)."""
import re,sys,numpy as np
from PIL import Image,ImageDraw
D=sys.argv[1];W,H=640,360
C={}
for l in open(D+'/draws.txt',errors='replace'):
    m=re.search(r'draw (\d+) world=(\d) vs=(\d+) ps=(\d+)',l)
    if m:cur=int(m[1]);continue
    if l.startswith(' c0(') and cur not in C:C[cur]=np.array([[float(x) for x in q.split()] for q in re.findall(r' c[0-3]\(([^)]*)\)',l)])
O=[]
for l in open(D+'/geo.txt'):
    a=re.search(r' m=([^ ]+)',l);v=re.search(r'v=(.*)',l);h=re.match(r'obj draw=(\d+) cull=(\d+) atest=(\d+) blend=(\d+).*? vs=(\d+) ps=(\d+) color=(\w+)',l)
    if not(a and v and h):continue
    M=np.array([float(x) for x in a[1].strip(',').split(',')]).reshape(4,3);p=np.array([[int(y) for y in x.split(',')] for x in v[1].strip().split(';') if x.count(',')==3],float)
    if len(p)>=3:O.append((int(h[1]),int(h[6]),int(h[4]),h[7],(p[:,:3]*.125)@M[:3]+M[3]))
vp=np.median(np.array([C[o[0]] for o in O if o[0] in C]),0);print('camera rows',vp.round(3).tolist())
Z=np.full((H,W),1e18);I=np.full((H,W),-1)
for i,(d,ps,b,c,p) in enumerate(O):
    q=np.c_[p,np.ones(len(p))]@vp.T;t=q[:len(q)//3*3].reshape(-1,3,4)
    for T in t:
        if (T[:,3]<=5).any():continue
        s=np.c_[(T[:,0]/T[:,3]*.5+.5)*W,(.5-T[:,1]/T[:,3]*.5)*H];x0,y0=np.maximum(np.floor(s.min(0)),0).astype(int);x1,y1=np.minimum(np.ceil(s.max(0)),[W-1,H-1]).astype(int)
        if x1<x0 or y1<y0:continue
        X,Y=np.meshgrid(np.arange(x0,x1+1)+.5,np.arange(y0,y1+1)+.5);e=lambda a,b:(b[0]-a[0])*(Y-a[1])-(b[1]-a[1])*(X-a[0]);A=e(s[0],s[1]);B=e(s[1],s[2]);G=e(s[2],s[0]);S=A+B+G
        k=((A>=0)&(B>=0)&(G>=0))|((A<=0)&(B<=0)&(G<=0));k&=abs(S)>1e-9
        if not k.any():continue
        S=np.where(abs(S)>1e-9,S,1);iz=(B/T[0,3]+G/T[1,3]+A/T[2,3])/S;z=1/np.where(iz>0,iz,1e-18);sub=Z[y0:y1+1,x0:x1+1];k&=z<sub-.02;sub[k]=z[k];I[y0:y1+1,x0:x1+1][k]=i
rng=np.random.default_rng(3);pal=np.r_[rng.integers(50,256,(len(O),3)),[[0,0,0]]];im=Image.fromarray(pal[I].astype(np.uint8)).resize((1280,720),0);dr=ImageDraw.Draw(im)
for i,(d,ps,b,c,p) in enumerate(O):
    k=np.argwhere(I==i)
    if len(k)>120:y,x=k[np.argmin(abs(k-np.median(k,0)).sum(1))];s='%d/%d%s'%(d,ps,'b' if b else '');dr.text((x*2-12,y*2-5),s,fill=(0,0,0));dr.text((x*2-13,y*2-6),s,fill=(255,255,255))
im.save('pick_%s.png'%D);np.save('pick_%s.npy'%D,np.array([o[0] for o in O]+[-1])[I]);print(D,len(O),'objects')
