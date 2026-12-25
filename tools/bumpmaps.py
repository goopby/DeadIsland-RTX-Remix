"""Build a Remix material mod from the game's own bump maps.
make.py OUT TEXHASH.EXE LOG DUMP... : DUMPs are F7 recordings, LOG the DI-camera.log with paint_log=1 (which texture each shader shows)."""
import re,os,sys,struct,subprocess,numpy as np
OUT,EXE,LOG,DUMPS=sys.argv[1],os.path.abspath(sys.argv[2]),sys.argv[3],sys.argv[4:]
def decode(p):
    b=open(p,'rb').read();h,b=b.split(b'\n',1);w,hh,fmt,pitch,rows=h.split()[:5];w,hh,pitch,rows=int(w),int(hh),int(pitch),int(rows);fmt=fmt.decode()
    if fmt in('35545844','31545844'):
        d5=fmt!='31545844';z=16 if d5 else 8;a=np.frombuffer(b,np.uint8,pitch*rows).reshape(rows,pitch)[:,:(w+3)//4*z].reshape(rows,-1,z)
        c=a[:,:,8:] if d5 else a;c0=c[...,0].astype(int)|c[...,1].astype(int)<<8;c1=c[...,2].astype(int)|c[...,3].astype(int)<<8
        u=lambda x:np.stack([(x>>11)/31,(x>>5&63)/63,(x&31)/31],-1);p0,p1=u(c0),u(c1);f=((c0>c1)|d5)[...,None]
        P=np.stack([p0,p1,np.where(f,(2*p0+p1)/3,(p0+p1)/2),np.where(f,(p0+2*p1)/3,0)],2);bi,bj=np.indices(c0.shape);o=np.ones((rows*4,c0.shape[1]*4,4),np.float32)
        for y in range(4):
            for x in range(4):o[y::4,x::4,:3]=P[bi,bj,c[...,4+y].astype(int)>>(2*x)&3]
        if d5:
            A0,A1=a[...,0]/255.,a[...,1]/255.;q=sum(a[...,2+k].astype(np.uint64)<<np.uint64(8*k) for k in range(6));e=a[...,0]>a[...,1]
            T=np.stack([A0,A1]+[np.where(e,((8-k)*A0+(k-1)*A1)/7,((6-k)*A0+(k-1)*A1)/5 if k<6 else (0. if k==6 else 1.)) for k in range(2,8)],-1)
            for y in range(4):
                for x in range(4):o[y::4,x::4,3]=T[bi,bj,(q>>np.uint64(3*(4*y+x))&np.uint64(7)).astype(int)]
    elif fmt in('00000015','00000016'):o=np.frombuffer(b,np.uint8,pitch*rows).reshape(rows,pitch)[:,:w*4].reshape(rows,w,4)[...,[2,1,0,3]]/np.float32(255)
    else:return None
    return o[:hh,:w]
def octa(n):                                   # Remix stores bumps as a hemisphere folded flat into two channels
    n=n/np.maximum(np.linalg.norm(n,axis=-1,keepdims=True),1e-6);p=n[...,:2]/np.abs(n).sum(-1,keepdims=True)
    return np.stack([p[...,0]+p[...,1],p[...,0]-p[...,1]],-1)*.5+.5
def dds(path,n):
    data=b'';k=0;h,w=n.shape[:2];H,W=h,w
    while True:
        e=(octa(n)*255+.5).clip(0,255).astype(np.uint8);z=np.zeros(e.shape[:2]+(1,),np.uint8);data+=np.concatenate([z,e[...,1:2],e[...,0:1],z+255],-1).tobytes();k+=1
        if w==1 and h==1:break
        a=n[:h//2*2 if h>1 else 1,:w//2*2 if w>1 else 1]
        if h>1:a=(a[0::2]+a[1::2])/2
        if w>1:a=(a[:,0::2]+a[:,1::2])/2
        n=a;h,w=n.shape[:2]
    head=struct.pack('<4s7I44x',b'DDS ',124,0x2100F,H,W,W*4,0,k)+struct.pack('<2I4s5I',32,0x41,b'\0\0\0\0',32,0xff0000,0xff00,0xff,0xff000000)+struct.pack('<5I',0x401008,0,0,0,0)
    assert len(head)==128;open(path,'wb').write(head+data)
shown={}
for m in re.finditer(r'paint ps=(\d+) vs=\d+ slot \S+->(\d+) .*? x([\d.]+)',open(LOG,errors='ignore').read()):shown[m[1]]=(m[2],float(m[3]))
mats={};why={}
for D in DUMPS:
    used=set(re.findall(r' t\d+=(\w+)',open(D+'/mats.txt').read()));files=[D+'/'+f for f in os.listdir(D) if f[4:-4] in used];ID={} # the folder also holds pictures of older recordings
    for i in range(0,len(files),150):
        for l in subprocess.check_output([EXE]+files[i:i+150],text=True).split('\n'):
            q=l.rsplit(' ',2)
            if len(q)==3:ID[re.search(r'tex_(\w+)\.raw',q[0])[1]]=q[1]
    L=open(D+'/mats.txt').read().split('\n')
    for i,l in enumerate(L):
        m=re.match(r'mat draw=(\d+) vs=(\d+) ps=(\d+) slot=',l)
        if not m or m[3] not in shown:continue
        ps=m[3];T=dict(re.findall(r' t(\d+)=(\w+)',l));slot,scale=shown[ps]
        if slot not in T or T[slot] not in ID or ID[T[slot]] in mats:continue
        t=open(D+'/ps%s.asm'%ps,'rb').read().decode('latin1').replace('\0','');pc=[[float(y) for y in x.split(',')] for x in L[i+1].split()[1:]]
        sc={};now={};nrm=[];last={};spec=None;strength={}
        for a in t[t.index('ps_3_0'):].split('\n'):
            a=re.sub(r'\s+',' ',a.strip()).replace('_pp','').replace('_sat','')
            q=re.match(r'mul (r\d+)\.xy, c(\d+)\.(\w), v\d+',a)
            if q:now[q[1]]=pc[int(q[2])]['xyzw'.index(q[3])] if int(q[2])<len(pc) else 0;continue
            q=re.match(r'texld (r\d+), (\w+), s(\d+)',a)
            if q:sc[q[3]]=now.get(q[2],1.) if q[2][0]=='r' else 1.;last[q[1]]=q[3];continue
            q=re.match(r'mad r\d+\.\w\w, (r\d+)\.[wxyz]{4}, c\d+\.\w, c\d+\.\w',a)
            if q and q[1] in last and ('.wyzw' in a or '.xyzw'in a or '.wwwy' in a or '.xywy' in a or '.wxzy' in a) and last[q[1]] not in nrm:nrm.append(last[q[1]])
            q=re.match(r'(?:mul|mov) oC0\.w, (r\d+)\.y(?:, c(\d+)\.(\w))?',a)
            if q and q[1] in last:spec=(last[q[1]],pc[int(q[2])]['xyzw'.index(q[3])] if q[2] and int(q[2])<16 else 1.)
        g=re.search(r'mov(?:_pp|_sat|_sat_pp)? oC1\.w, c(\d+)\.(\w)',t);thin=False
        if g:
            d=re.search(r'def c%s, (.*)'%g[1],t);v=[float(x) for x in d[1].split(',')] if d else pc[int(g[1])] if int(g[1])<16 else [0]*4
            thin=int(256*v['xyzw'.index(g[2])]+.5)==1
        same=[k for k in nrm if k in T and abs(sc.get(k,1)-scale)<.01];other=[k for k in nrm if k in T and k not in same]
        N=None
        try:
            if same:
                a=decode('%s/tex_%s.raw'%(D,T[same[0]]))
                if a is not None:N=a
                rep=1
            elif other and scale==1 and sc[other[0]]>1:
                a=decode('%s/tex_%s.raw'%(D,T[other[0]]));f=sc[other[0]];rep=int(round(f))
                if a is not None and abs(rep-f)<.01:
                    while a.shape[0]*rep>2048 and a.shape[0]>32:a=(a[0::2,0::2]+a[1::2,0::2]+a[0::2,1::2]+a[1::2,1::2])/4
                    if a.shape[0]*rep<=2048 and a.shape[1]*rep<=2048:N=np.tile(a,(rep,rep,1))
        except Exception as e:why[ps]=repr(e)[:80]
        rough=.7
        if spec and spec[0] in T:
            a=decode('%s/tex_%s.raw'%(D,T[spec[0]]))
            if a is not None:rough=round(float(np.clip(.8-.45*min(1,a[...,1].mean()*spec[1]),.35,.8)),2)
        mats[ID[T[slot]]]=dict(ps=ps,thin=thin,rough=rough,n=N,scale=scale)
for x in re.finditer(r'baked ps=\d+ \S+ from=(\w+) is=(\w+)',open(LOG,errors='ignore').read()):
    if x[1] in mats:mats[x[2]]=mats[x[1]]
os.makedirs(OUT+'/textures',exist_ok=True)
o='#usda 1.0\n(\n    defaultPrim = "RootNode"\n    upAxis = "Y"\n)\n\nover "RootNode"\n{\n    over "Looks"\n    {\n';c=0
for h,m in sorted(mats.items()):
    nl=''
    if m['n'] is not None:
        a=m['n'];x=a[...,3]*2-1;y=-(a[...,1]*2-1);x,y=(x,y) if m['thin'] else (x-x.mean(),y-y.mean());z=np.sqrt(np.clip(1-x*x-y*y,.02,1));dds(OUT+'/textures/%s_n.dds'%h,np.stack([x,y,z],-1).astype(np.float32));c+=1
        nl='                asset inputs:normalmap_texture = @./textures/%s_n.dds@ (\n                    colorSpace = "raw"\n                )\n                int inputs:encoding = 0\n'%h
    if m['thin']:nl+='                color3f inputs:subsurface_transmittance_color = (0.7, 0.68, 0.42)\n                float inputs:subsurface_measurement_distance = 0.1\n                color3f inputs:subsurface_single_scattering_albedo = (0.75, 0.75, 0.5)\n                float inputs:subsurface_volumetric_anisotropy = 0\n'
    if not nl:continue
    o+='''        def Material "mat_%s"
        {
            token outputs:mdl:surface.connect = </RootNode/Looks/mat_%s/Shader.outputs:out>

            def Shader "Shader"
            {
                uniform token info:implementationSource = "sourceAsset"
                uniform asset info:mdl:sourceAsset = @AperturePBR_Opacity.mdl@
                uniform token info:mdl:sourceAsset:subIdentifier = "AperturePBR_Opacity"
                float inputs:reflection_roughness_constant = %s
                float inputs:metallic_constant = 0
%s                token outputs:out (
                    renderType = "material"
                )
            }
        }
'''%(h,h,m['rough'],nl)
open(OUT+'/mod.usda','w',newline='\n').write(o+'    }\n}\n')
print(len(mats),'textures,',c,'with bump maps; without:',sorted({m['ps'] for m in mats.values() if m['n'] is None}),why)
