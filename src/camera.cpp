#include <tuple>
#define NOMINMAX
#include <map>
#include <array>
#include <windows.h>
#pragma comment(lib,"user32")
#include <d3d9.h>
#include <cstdio>
#include <share.h>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <unordered_map>
#include <bitset>
#include <unordered_set>
#include <vector>
#include <mutex>
static char logPath[MAX_PATH],iniPath[MAX_PATH];
static FILE* logFile;
static void openLog(){
    char dir[MAX_PATH]={};
    GetModuleFileNameA(nullptr,dir,MAX_PATH);
    auto slash=strrchr(dir,'\\'); if(!slash)return; slash[1]=0;
    sprintf_s(logPath,"%sDI-camera.log",dir);
    sprintf_s(iniPath,"%sDI-camera.ini",dir);
    logFile=_fsopen(logPath,"w",_SH_DENYNO);
}
// ---- vertex shader inspection -------------------------------------------------
// Finds every constant base b where c[b]..c[b+3] all feed dp4/m4x4, i.e. possible matrices.
struct ShaderInfo{int base[8];int n=0;};
static ShaderInfo parseVS(const DWORD* t){
    ShaderInfo s; bool used[260]={};
    if(!t)return s;
    const bool sm1=((t[0]>>8)&0xff)<2; ++t;
    for(int guard=0;guard<65536;guard++){
        DWORD op=*t++; WORD code=(WORD)op;
        if(code==0xFFFF)break;
        if(code==0xFFFE){t+=(op>>16)&0x7fff;continue;}
        int len=(op>>24)&15;
        if(sm1){len=0; if(code==81)len=5; else while(t[len]&0x80000000)++len;}
        if(code==9||code==20)for(int i=1;i<len;i++){
            DWORD p=t[i]; int type=((p>>28)&7)|((p>>8)&0x18),num=p&0x7ff;
            if(!(p&0x80000000)||type!=2||(p&0x2000)||num>252)continue;
            for(int k=0;k<(code==20?4:1);k++)used[num+k]=true;
        }
        t+=len;
    }
    for(int b=0;b<=252&&s.n<8;b++)if(used[b]&&used[b+1]&&used[b+2]&&used[b+3])s.base[s.n++]=b;
    return s;
}
enum Mode{ORIGINAL=0,FILTERED=1,LEGACY=2,MODES=3};
static const char* modeName[]={"ORIGINAL (no ray tracing)","FILTERED (world only)","LEGACY (old behaviour)"};

// ---- data flow through a shader ------------------------------------------------
// Tracks, per register component, which inputs (VS: bit 0 = first UV set, bit 1 = anything else)
// or which samplers (PS: bit n = sampler n) a value came from.
struct Flow{unsigned out[16][4]={},col[4][4]={};int uvReg=-1;struct Dcl{int reg,usage,index;size_t at;};std::vector<Dcl> outs;};
static Flow trace(const std::vector<DWORD>&t){
    Flow f;if(t.empty())return f;
    const bool pixel=(t[0]>>16)==0xffff;unsigned tmp[32][4]={};
    auto type=[](DWORD p){return ((p>>28)&7)|((p>>8)&0x18);};
    for(size_t i=1;i<t.size();){
        DWORD op=t[i];WORD code=(WORD)op;if(code==0xffff)break;
        if(code==0xfffe){i+=1+((op>>16)&0x7fff);continue;}
        size_t len=(op>>24)&15,a=i+1;i+=1+len;if(i>t.size())break;
        if(code==31){
            if(!pixel&&len>=2){int us=t[a]&31,ix=(t[a]>>16)&15,rg=t[a+1]&0x7ff,ty=type(t[a+1]);
                if(ty==1&&us==5&&ix==0)f.uvReg=rg; if(ty==6)f.outs.push_back({rg,us,ix,a});}
            continue;
        }
        if(code==81||code==48||code==47||len<2)continue;
        DWORD d=t[a];int dn=d&0x7ff,dt=type(d);
        std::vector<DWORD> src;for(size_t q=a+1;q<a+len;q++){src.push_back(t[q]);if(t[q]&0x2000)q++;}
        auto rd=[&](DWORD p,int c)->unsigned{int n=p&0x7ff,ty=type(p),w=(p>>(16+2*c))&3;
            if(ty==0&&n<32)return tmp[n][w]; if(ty==1&&!pixel)return n==f.uvReg?1u:2u; return 0;};
        unsigned v[4]={};
        if(code==66||code==95||code==93){unsigned b=src.size()>1?1u<<(src[1]&15):0;for(auto&x:v)x=b;}
        else{
            bool each=code==1||code==2||code==3||code==4||code==5||code==10||code==11||code==12||code==13||code==18||code==19||code==35||code==88;
            for(auto p:src)for(int c=0;c<4;c++)if(each)v[c]|=rd(p,c);else for(auto&x:v)x|=rd(p,c);
        }
        unsigned (*dst)[4]=dt==0&&dn<32?tmp:dt==6&&dn<16?f.out:dt==8&&dn<4?f.col:nullptr;
        if(dst)for(int c=0;c<4;c++)if(d&(1u<<(16+c)))dst[dn][c]=v[c];
    }
    return f;
}
// ---- copies of dynamic vertex buffers, so per-object matrices can be read back ----
struct VBCopy{std::vector<unsigned char> data;void* ptr=nullptr;UINT off=0,size=0;};
static std::mutex vbLock;static std::unordered_map<void*,VBCopy> vbCopies;
typedef HRESULT(STDMETHODCALLTYPE*LockFn)(IDirect3DVertexBuffer9*,UINT,UINT,void**,DWORD);
typedef HRESULT(STDMETHODCALLTYPE*UnlockFn)(IDirect3DVertexBuffer9*);
struct Real{LockFn lock;UnlockFn unlock;};static std::unordered_map<void**,Real> realFns; // one entry per function table
static Real realOf(void*b){std::lock_guard<std::mutex> g(vbLock);return realFns[*(void***)b];}
static HRESULT STDMETHODCALLTYPE hookLock(IDirect3DVertexBuffer9*b,UINT o,UINT n,void**p,DWORD fl){
    HRESULT h=realOf(b).lock(b,o,n,p,fl);
    if(SUCCEEDED(h)&&p&&*p&&!(fl&D3DLOCK_READONLY)){std::lock_guard<std::mutex> g(vbLock);auto i=vbCopies.find(b);
        if(i!=vbCopies.end()){auto&c=i->second;c.off=o;c.size=n?n:(UINT)c.data.size()-o;c.ptr=*p;}}
    return h;
}
static HRESULT STDMETHODCALLTYPE hookUnlock(IDirect3DVertexBuffer9*b){
    {std::lock_guard<std::mutex> g(vbLock);auto i=vbCopies.find(b);
     if(i!=vbCopies.end()&&i->second.ptr){auto&c=i->second;if(c.off<=c.data.size()&&c.size<=c.data.size()-c.off)memcpy(c.data.data()+c.off,c.ptr,c.size);c.ptr=nullptr;}}
    return realOf(b).unlock(b);
}
static void trackVB(IDirect3DVertexBuffer9*b,UINT len,DWORD usage){
    std::lock_guard<std::mutex> g(vbLock);
    void**v=*(void***)b;
    if(!realFns.count(v)&&v[11]!=(void*)hookLock){DWORD o;
        if(VirtualProtect(v+11,2*sizeof(void*),PAGE_EXECUTE_READWRITE,&o)){realFns[v]={(LockFn)v[11],(UnlockFn)v[12]};v[11]=(void*)hookLock;v[12]=(void*)hookUnlock;VirtualProtect(v+11,2*sizeof(void*),o,&o);}
        else if(logFile)fprintf(logFile,"ERROR cannot watch vertex buffers\n");}
    vbCopies.erase(b);
    if((usage&D3DUSAGE_DYNAMIC)&&len<=8u<<20)vbCopies[b].data.resize(len);
}
// Register of a named shader constant, from the constant table the compiler leaves in the shader.
static int constReg(const std::vector<DWORD>&t,const char*name,int want=2){
    for(size_t i=1;i<t.size();){
        DWORD op=t[i];if((op&0xffff)!=0xfffe)break;
        size_t n=(op>>16)&0x7fff;if(n<8||i+1+n>t.size()||t[i+1]!=0x42415443){i+=1+n;continue;}
        const char*b=(const char*)&t[i+2];size_t size=(n-1)*4;DWORD count,info;memcpy(&count,b+12,4);memcpy(&info,b+16,4);
        for(DWORD k=0;k<count&&info+(k+1)*20<=size;k++){
            DWORD at;WORD set,reg;memcpy(&at,b+info+k*20,4);memcpy(&set,b+info+k*20+4,2);memcpy(&reg,b+info+k*20+6,2);
            if(at<size&&set==want&&!strncmp(b+at,name,size-at)&&strlen(name)<size-at)return reg;
        }
        return -1;
    }
    return -1;
}
#define XXH_INLINE_ALL
#include "xxhash.h"
#include "material.inc"
#include "normals.inc"
struct DrawKey{INT base;UINT start,count;bool up;};
struct Code{std::vector<DWORD> t;unsigned id=0;};
static size_t codeLen(const DWORD* t){size_t n=1;while(n<65536){DWORD op=t[n];WORD c=(WORD)op;if(c==0xFFFF)return n+1;if(c==0xFFFE)n+=1+((op>>16)&0x7fff);else{n++;while(n<65536&&(t[n]&0x80000000)&&0)n++;if(((t[0]>>8)&0xff)>=2)n+=(op>>24)&15;else if(c==81)n+=5;else while(t[n]&0x80000000)n++;}}return 0;}
struct Device final:IDirect3DDevice9 {
    // F7 diagnostic: one frame of world draws plus the shaders they use, written to DI-dump.
    std::unordered_map<void*,Code> vsCode,psCode; unsigned nextId=1;
    IDirect3DPixelShader9* ps=nullptr; IDirect3DBaseTexture9* tex[16]={}; UINT vbStride=0;
    FILE* dump=nullptr; bool k7=false; std::unordered_set<unsigned> dumped; char dumpDir[MAX_PATH]={};
    void keep(std::unordered_map<void*,Code>&m,void*p,const DWORD*t){size_t n=t?codeLen(t):0;if(n){auto&c=m[p];c.t.assign(t,t+n);c.id=nextId++;}}
    void saveCode(const char*k,const Code&c){
        if(!c.id||!dumped.insert(c.id).second)return;
        char p[MAX_PATH];sprintf_s(p,"%s\\%s%u.bin",dumpDir,k,c.id);FILE*f=nullptr;fopen_s(&f,p,"wb");if(f){fwrite(c.t.data(),4,c.t.size(),f);fclose(f);}
    }
    void startDump(){
        strcpy_s(dumpDir,logPath);auto q=strrchr(dumpDir,'\\');if(!q)return;q[1]=0;strcat_s(dumpDir,"DI-dump");CreateDirectoryA(dumpDir,nullptr);
        dumped.clear();char p[MAX_PATH];sprintf_s(p,"%s\\draws.txt",dumpDir);fopen_s(&dump,p,"w");
    }
    void dumpDraw(const DrawKey&k,bool world){
        auto&v=vsCode[vs];auto&p=psCode[ps];saveCode("vs",v);saveCode("ps",p);
        fprintf(dump,"freq %08x %08x %08x s2=%p+%u/%u ",st[0].freq,st[1].freq,st[2].freq,st[2].b,st[2].off,st[2].stride);fprintf(dump,"draw %u world=%d vs=%u ps=%u target=%p blend=%lu zwrite=%lu tris=%u base=%d start=%u vb=%p+%u stride=%u ib=%p src=%lu dst=%lu op=%lu bias=%08lx mask=%lx\n",draws,world,v.id,p.id,target,rs[D3DRS_ALPHABLENDENABLE],rs[D3DRS_ZWRITEENABLE],k.count,k.base,k.start,vb,vbOffset,vbStride,ib,rs[D3DRS_SRCBLEND],rs[D3DRS_DESTBLEND],rs[D3DRS_BLENDOP],rs[D3DRS_DEPTHBIAS],rs[D3DRS_COLORWRITEENABLE]);
        IDirect3DVertexDeclaration9*d=nullptr;D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH+1];UINT n=MAXD3DDECLLENGTH+1;
        if(SUCCEEDED(raw->GetVertexDeclaration(&d))&&d){if(SUCCEEDED(d->GetDeclaration(e,&n)))for(UINT i=0;i<n&&e[i].Stream!=0xff;i++)fprintf(dump," decl s%u+%u type=%u usage=%u.%u",e[i].Stream,e[i].Offset,e[i].Type,e[i].Usage,e[i].UsageIndex);d->Release();}
        fputc('\n',dump);
        for(int i=0;i<16;i++)if(tex[i]){D3DSURFACE_DESC q={};if(tex[i]->GetType()==D3DRTYPE_TEXTURE)((IDirect3DTexture9*)tex[i])->GetLevelDesc(0,&q);fprintf(dump," t%d=%p:%ux%u:%08x:u%lu",i,tex[i],q.Width,q.Height,q.Format,q.Usage);}
        fputc('\n',dump);
        for(int i=0;i<24;i++)fprintf(dump," c%d(%.6g %.6g %.6g %.6g)",i,c[i][0],c[i][1],c[i][2],c[i][3]);if(!world)for(int i=0;i<8;i++)fprintf(dump," p%d(%.6g %.6g %.6g %.6g)",i,pc[i][0],pc[i][1],pc[i][2],pc[i][3]);
        fputc('\n',dump);
    }
    IDirect3DDevice9* raw;
    IDirect3DVertexShader9* vs=nullptr;
    IDirect3DSurface9 *target=nullptr,*back=nullptr;
    IDirect3DVertexBuffer9* vb=nullptr; UINT vbOffset=0; IDirect3DIndexBuffer9* ib=nullptr;
    DWORD rs[256]={};
    std::unordered_map<void*,ShaderInfo> shaders;
    UINT bw=0,bh=0;
    float c[256][4]={};
    unsigned frame=0; ULONGLONG next=0; bool sample=false,presents=false;
    // counters for the current frame
    unsigned draws=0,sent=0,transforms=0,rNoCam=0,rTarget=0,rBlend=0,rScale=0,rOtherCam=0,rDup=0,repeats=0,backDraws=0;
    unsigned switches=0,stateBlocks=0,minSent=~0u,maxSent=0,zeroFrames=0,frames=0;
    struct Pass{IDirect3DSurface9* id;float x;unsigned votes;UINT w,h;D3DFORMAT f;};
    Pass passes[64]={}; unsigned passCount=0; Pass primary={};
    std::unordered_set<unsigned long long> seen,seenGeo;
    D3DMATRIX view={},proj={}; bool haveCam=false,applied=false;
    IDirect3DQuery9* query=nullptr; int owned=0;
    struct Stream{IDirect3DVertexBuffer9*b=nullptr;UINT off=0,stride=0,freq=1;} st[16];
    std::unordered_map<void*,IDirect3DVertexShader9*> patched; // null = no change needed
    std::unordered_map<void*,std::pair<unsigned,unsigned>> colorSlots; // samplers feeding colour, normal
    unsigned copies=0,noMatrix=0,noColor=0,noUV=0;
    void forgetVS(void*p){auto i=patched.find(p);if(i==patched.end())return;auto o=i->second;patched.erase(i);if(o){ULONG b=refs();o->Release();owned-=(int)(b-refs());}}
    ULONG refs(){raw->AddRef();return raw->Release();} bool hidden=false,queryFailed=false;
    UINT interval=3000; int mode=ORIGINAL; bool hud=false,hudDone=false,k8=false,k9=false;

    Device(IDirect3DDevice9* d):raw(d){
        defaults(); findBack(); readTuning();
        int m=GetPrivateProfileIntA("filter","start_mode",0,iniPath); mode=(m>=0&&m<MODES)?m:0;
        hud=GetPrivateProfileIntA("filter","hud",0,iniPath)!=0; interval=GetPrivateProfileIntA("filter","log_ms",3000,iniPath);
        if(logFile){fprintf(logFile,"Device ready %ux%u mode=%s hud=%d\n",bw,bh,modeName[mode],hud);fflush(logFile);}
    }
    bool lampLog=false;
    void readTuning(){char b[32];GetPrivateProfileStringA("filter","lamp_scale","1",b,32,iniPath);lampScale=std::max(0.f,(float)atof(b));
        GetPrivateProfileStringA("filter","flashlight_scale","1",b,32,iniPath);flashScale=std::max(0.f,(float)atof(b));
        GetPrivateProfileStringA("filter","flashlight_cone","50",b,32,iniPath);flashCone=std::min(150.f,std::max(5.f,(float)atof(b)));
        tints=GetPrivateProfileIntA("filter","tints",1,iniPath)!=0;lampBox=GetPrivateProfileIntA("filter","lamp_box",1,iniPath)!=0;smoothN=GetPrivateProfileIntA("filter","smooth_normals",1,iniPath)!=0;lampDrop=GetPrivateProfileIntA("filter","lamp_drop",1,iniPath)!=0;decals=GetPrivateProfileIntA("filter","decals",1,iniPath)!=0;bakeOn=GetPrivateProfileIntA("filter","full_colours",1,iniPath)!=0;veilOn=GetPrivateProfileIntA("filter","blinds_pass_light",1,iniPath)!=0;
        {char q[32];GetPrivateProfileStringA("filter","leaf_pale",".45",q,32,iniPath);leafPale=std::min(1.f,std::max(0.f,(float)atof(q)));GetPrivateProfileStringA("filter","leaf_bright","1.35",q,32,iniPath);leafBright=std::max(.1f,(float)atof(q));}
readFixes();aims.clear();for(int i=1;i<33;i++){char k[16],t[256]={};sprintf_s(k,"beam%d",i);GetPrivateProfileStringA("filter",k,"",t,sizeof t,iniPath);Aim a;auto v=a.v;int got=sscanf(t,"%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f",v,v+1,v+2,v+3,v+4,v+5,v+6,v+7,v+8,v+9,v+10);if(got<7)break;a.at=got>=10;if(got<11)v[10]=1;aims.push_back(a);}{char q[32];const char*gn[3]={"round_gain","spot_gain","window_gain"};for(int i=0;i<3;i++){GetPrivateProfileStringA("filter",gn[i],"1",q,32,iniPath);gains[i]=std::max(0.f,(float)atof(q));}GetPrivateProfileStringA("filter","shade_glow","1",q,32,iniPath);shadeGlow=std::max(0.f,(float)atof(q));shades=shadeGlow>0;GetPrivateProfileStringA("filter","shade_white","0.35",q,32,iniPath);shadeWhite=std::min(1.f,std::max(0.f,(float)atof(q)));GetPrivateProfileStringA("filter","window_glow","1",q,32,iniPath);emitScale=std::max(0.f,(float)atof(q));}glows=GetPrivateProfileIntA("filter","glows",1,iniPath)!=0;paintLog=GetPrivateProfileIntA("filter","paint_log",0,iniPath)!=0;useLamps=GetPrivateProfileIntA("filter","lamps",1,iniPath)!=0;GetPrivateProfileStringA("filter","lamp_cap","5",b,32,iniPath);lampCap=std::max(.01f,(float)atof(b));GetPrivateProfileStringA("filter","spot_cap","20",b,32,iniPath);spotCap=std::max(.01f,(float)atof(b));lampRepeat=GetPrivateProfileIntA("filter","lamp_repeat",1,iniPath)!=0;objLog=GetPrivateProfileIntA("filter","obj_log",0,iniPath)!=0;lampFreeze=GetPrivateProfileIntA("filter","lamp_freeze",0,iniPath)!=0;lampFrom=GetPrivateProfileIntA("filter","lamp_from",0,iniPath);lampTo=GetPrivateProfileIntA("filter","lamp_to",999,iniPath);lampLog=GetPrivateProfileIntA("filter","lamp_log",0,iniPath)!=0;}
    void defaults(){memset(rs,0,sizeof rs);rs[D3DRS_ZWRITEENABLE]=1;rs[D3DRS_COLORWRITEENABLE]=15;rs[D3DRS_SRCBLEND]=2;rs[D3DRS_DESTBLEND]=1;}
    void findBack(){
        IDirect3DSurface9* s=nullptr; back=nullptr;
        if(SUCCEEDED(raw->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&s))&&s){D3DSURFACE_DESC q={};s->GetDesc(&q);bw=q.Width;bh=q.Height;back=s;s->Release();}
        target=back;
    }
    // Remix sends draws made inside an occlusion query to the game's own renderer.
    void hide(){
        if(hidden||queryFailed)return;
        if(!query){
            ULONG before=refs();
            if(FAILED(raw->CreateQuery(D3DQUERYTYPE_OCCLUSION,&query))||!query){query=nullptr;queryFailed=true;if(logFile){fprintf(logFile,"ERROR occlusion query unavailable\n");fflush(logFile);}return;}
            owned+=(int)(refs()-before);
        }
        hidden=SUCCEEDED(query->Issue(D3DISSUE_BEGIN));
    }
    void show(){if(hidden){query->Issue(D3DISSUE_END);hidden=false;}}
    void dropQuery(){show();if(query){ULONG b=refs();auto q=query;query=nullptr;q->Release();owned-=(int)(b-refs());}}
    ULONG release(){
        ULONG r=raw->Release();
        if(r&&owned>0&&(int)r==owned){
            raw->AddRef();if(query){auto q=query;query=nullptr;hidden=false;q->Release();}
            for(auto&p:patched)if(p.second)p.second->Release();patched.clear();if(whiteTex){auto w=whiteTex;whiteTex=nullptr;w->Release();}for(auto&b:bakes)if(b.second)b.second->Release();bakes.clear();sameBake.clear();bakeBytes=0;owned=0;r=raw->Release();
        }
        if(!r)delete this;
        return r;
    }
    void beforeReset(){stageMode=-1;texScale=1;smalls.clear();paints.clear();lamps.clear();flashSeen=0;memset(pc,0,sizeof pc);dropQuery();vs=nullptr;target=back=nullptr;vb=nullptr;ib=nullptr;ps=nullptr;memset(tex,0,sizeof tex);for(auto&x:st)x=Stream{};memset(c,0,sizeof c);passCount=0;primary={};haveCam=applied=false;}
    void afterReset(){defaults();findBack();}
    void restore(){
        if(!applied)return;
        D3DMATRIX id={};for(int k=0;k<4;k++)id.m[k][k]=1;
        raw->SetTransform(D3DTS_VIEW,&id);raw->SetTransform(D3DTS_PROJECTION,&id);applied=false;
    }
    void keys(){
        DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        bool front=pid==GetCurrentProcessId();
        bool a=front&&(GetAsyncKeyState(VK_F9)&0x8000),b=front&&(GetAsyncKeyState(VK_F8)&0x8000);
        if(a&&!k9){mode=mode==ORIGINAL?FILTERED:ORIGINAL;restore();if(logFile){fprintf(logFile,"frame %u F9 -> %s\n",frame,modeName[mode]);fflush(logFile);}}
        if(b&&!k8){hud=!hud;if(logFile){fprintf(logFile,"frame %u F8 -> hud %d\n",frame,hud);fflush(logFile);}}
        if(dump){fclose(dump);dump=nullptr;if(logFile){fprintf(logFile,"dump written\n");fflush(logFile);}}
        bool e=front&&(GetAsyncKeyState(VK_F7)&0x8000);if(e&&!k7)startDump();k7=e;
        k9=a;k8=b;
    }
    void endFrame(){
        show();
        ageLamps();diffObjects();
        // Keep last frame's world target unless another one clearly beats it, so it cannot flip-flop.
        unsigned best=2,keep=0;int pick=-1,old=-1;
        for(unsigned i=0;i<passCount;i++){
            auto&p=passes[i]; if(p.w!=bw||p.h!=bh)continue;
            if(p.votes>best){best=p.votes;pick=i;}
            if(p.id==primary.id&&fabsf(p.x/primary.x-1)<.1f&&p.votes>keep){keep=p.votes;old=i;}
        }
        if(old>=0&&keep>2&&keep*2>=best)pick=old;
        Pass now=pick>=0?passes[pick]:Pass{};
        if(now.id!=primary.id)++switches;
        primary=now;
        ++frame;++frames;minSent=std::min(minSent,sent);maxSent=std::max(maxSent,sent);if(!sent)++zeroFrames;
        if(sample&&logFile){
            fprintf(logFile,"frame %u mode=%d hud=%d draws=%u world=%u | skipped: nocam=%u target=%u blend=%u scale=%u othercam=%u dup=%u | repeats=%u back=%u\n",
                frame,mode,hud,draws,sent,rNoCam,rTarget,rBlend,rScale,rOtherCam,rDup,repeats,backDraws);
            fprintf(logFile,"  target %p fmt=%d x=%.4f votes=%u; since last: frames=%u world min=%u max=%u zero=%u switches=%u stateblocks=%u gameTransforms=%u\n",
                primary.id,primary.f,primary.x,primary.votes,frames,minSent,maxSent,zeroFrames,switches,stateBlocks,transforms);
            fprintf(logFile,"  overlays: seen=%u sent=%u unreadable=%u glows=%u shades=%u emitters=%u copies=%u noMatrix=%u noColor=%u noUV=%u\n",decalCount,decalSent,decalBad,glowCount,shadeCount,emitCount,copies,noMatrix,noColor,noUV);
            fprintf(logFile,"  lamps known=%u drawn=%u bad=%u scale=%.3f unsent=%u flashlight=%d (%.2f %.2f %.2f range %.0f)\n",(unsigned)lamps.size(),lampDraws,lampBad,lampScale,mode==FILTERED&&useLamps&&lamps.size()+1>fed?(unsigned)(lamps.size()+1-fed):0u,flashOn,flash[0],flash[1],flash[2],flash[3]>0?1/flash[3]:0.f);
            if(lampLog)for(auto&l:lamps)fprintf(logFile,"   %s p=(%.1f %.1f %.1f) d=(%.2f %.2f %.2f) box=%.0f range=%.0f phi=%.2f col=(%.2f %.2f %.2f) age=%u\n",l.box>0?"half ":l.spot?"spot ":"point",l.p[0],l.p[1],l.p[2],l.d[0],l.d[1],l.d[2],l.box,l.range,l.phi,l.col[0],l.col[1],l.col[2],frame-1-l.seen),fprintf(logFile,"        #%d box axis(back,ahead) (%.2f %.2f %.2f)(%.0f,%.0f) (%.2f %.2f %.2f)(%.0f,%.0f) (%.2f %.2f %.2f)(%.0f,%.0f)\n",(int)(&l-&lamps[0])+1,l.ex[0][0],l.ex[0][1],l.ex[0][2],l.ex[0][3],l.ex[0][4],l.ex[1][0],l.ex[1][1],l.ex[1][2],l.ex[1][3],l.ex[1][4],l.ex[2][0],l.ex[2][1],l.ex[2][2],l.ex[2][3],l.ex[2][4]);
            for(unsigned i=0;i<passCount;i++)fprintf(logFile,"  pass %p %ux%u fmt=%d x=%.4f votes=%u\n",passes[i].id,passes[i].w,passes[i].h,passes[i].f,passes[i].x,passes[i].votes);
            fflush(logFile);
        }
        if(sample){frames=zeroFrames=switches=maxSent=0;minSent=~0u;}
        if(sample)readTuning();fed=0;lampDraws=lampBad=0;probeLeft=60;curPrims=0;if(frame%900==0){meshes.clear();alphas.clear();}
        emitCount=glowCount=decalCount=decalSent=decalBad=shadeCount=copies=noMatrix=noColor=noUV=draws=sent=transforms=rNoCam=rTarget=rBlend=rScale=rOtherCam=rDup=repeats=backDraws=0;
        passCount=0;seen.clear();seenGeo.clear();haveCam=false;hudDone=false;
        auto t=GetTickCount64();sample=t>=next;if(sample)next=t+interval;
        keys();
    }
    static float dot(const float*a,const float*b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
    // Recognize the four dot-product rows of a perspective view-projection.
    bool readVP(int i,float (&v)[4][4]){
        memcpy(v,c[i],64);
        for(auto&r:v)for(float f:r)if(!std::isfinite(f))return false;
        float a=dot(v[0],v[0]),b=dot(v[1],v[1]),d=dot(v[3],v[3]);
        if(!(fabsf(d-1)<.015f&&a>.04f&&a<25&&b>.04f&&b<64))return false;
        if(fabsf(dot(v[0],v[1]))>.005f||fabsf(dot(v[0],v[3]))>.005f||fabsf(dot(v[1],v[3]))>.005f)return false;
        float z=dot(v[2],v[3])/d;
        for(int j=0;j<3;j++)if(fabsf(v[2][j]-z*v[3][j])>.003f)return false;
        return z>.99999f&&z<1.001f&&fabsf(v[2][3]-z*v[3][3])>.0001f;
    }
    void makeCamera(const float (&v)[4][4],D3DMATRIX&vw,D3DMATRIX&pr){
        float x=sqrtf(dot(v[0],v[0])),y=sqrtf(dot(v[1],v[1])),z=dot(v[2],v[3])/dot(v[3],v[3]),bias=v[2][3]-z*v[3][3];
        float cross[3]={v[0][1]*v[1][2]-v[0][2]*v[1][1],v[0][2]*v[1][0]-v[0][0]*v[1][2],v[0][0]*v[1][1]-v[0][1]*v[1][0]};
        float s=dot(cross,v[3])<0?-1.f:1.f; if(z<=1.000001f)z=1.00001f;
        vw={};pr={};
        for(int j=0;j<4;j++){vw.m[j][0]=v[0][j]/x;vw.m[j][1]=v[1][j]/y;vw.m[j][2]=s*v[3][j];}
        vw._44=1;pr._11=x;pr._22=y;pr._33=s*z;pr._34=s;pr._43=bias;
    }
    static unsigned long long mix(unsigned long long h,unsigned long long v){return (h^v)*1099511628211ull;}
    bool isWorld(const DrawKey&k){
        if(!vs||k.up||k.count<2){++rNoCam;return false;}
        // Two triangles are usually a full-screen effect; real flat pieces write depth and have a colour texture.
        const bool placed=(st[2].freq&D3DSTREAMSOURCE_INSTANCEDATA)&&st[2].stride>=48;
        if(k.count==2&&(!rs[D3DRS_ZWRITEENABLE]||(colorSlot()<0&&!placed))){++rNoCam;return false;}
        auto it=shaders.find(vs); float v[4][4]; bool ok=false;
        if(it!=shaders.end())for(int i=0;i<it->second.n&&!ok;i++)ok=readVP(it->second.base[i],v);
        if(!ok||fabsf(v[0][3])+fabsf(v[1][3])+fabsf(v[3][3])<.01f){++rNoCam;return false;}
        float x=sqrtf(dot(v[0],v[0])),y=sqrtf(dot(v[1],v[1]));
        if(!bh||fabsf(y/x*bh/bw-1)>.02f){++rScale;return false;}
        // Lights, decals, particles and other overlays blend; solid surfaces do not.
        if(rs[D3DRS_ALPHABLENDENABLE]||(rs[D3DRS_COLORWRITEENABLE]&7)!=7){++rBlend;return false;}
        unsigned p=0;while(p<passCount&&!(passes[p].id==target&&fabsf(passes[p].x/x-1)<.02f))++p;
        if(p==passCount&&p<64){D3DSURFACE_DESC q={};if(target)target->GetDesc(&q);passes[passCount++]={target,x,0,q.Width,q.Height,q.Format};}
        if(p<64)++passes[p].votes;
        if(!primary.id||target!=primary.id){++rTarget;return false;}
        if(fabsf(x/primary.x-1)>.1f){++rScale;return false;}
        D3DMATRIX vw,pr;makeCamera(v,vw,pr);
        if(!haveCam){view=vw;proj=pr;}
        else if(fabsf(vw._41-view._41)+fabsf(vw._42-view._42)+fabsf(vw._43-view._43)>1.f||fabsf(pr._11-proj._11)>.001f){++rOtherCam;return false;}
        unsigned long long h=1469598103934665603ull;
        for(auto q:{(unsigned long long)(size_t)vb,(unsigned long long)(size_t)ib,(unsigned long long)vbOffset,(unsigned long long)(UINT)k.base,(unsigned long long)k.start,(unsigned long long)k.count,(unsigned long long)(size_t)st[2].b,(unsigned long long)st[2].off})h=mix(h,q);
        if(!seenGeo.insert(h).second)++repeats;
        auto w=(const unsigned*)c;for(int i=0;i<1024;i++)h=mix(h,w[i]);
        if(!seen.insert(h).second){++rDup;return false;}
        return true;
    }
    // Screen-space pixel matrix used by the game's 2D shaders.
    bool isHud(){
        auto n=[](float a,float b){return fabsf(a-b)<.0001f;};
        return vs&&target==back&&n(c[0][0],1)&&n(c[0][1],0)&&n(c[0][2],0)&&n(c[1][0],0)&&n(c[1][1],1)&&c[3][0]>0&&c[3][1]<0&&fabsf(c[3][3]-1)<.01f;
    }
    // An orthographic fixed-function draw tells Remix to output its image now, so the HUD lands on top.
    void injectNow(){
        hudDone=true;show();restore();
        IDirect3DVertexShader9* v=nullptr;IDirect3DPixelShader9* p=nullptr;IDirect3DVertexDeclaration9* d=nullptr;IDirect3DVertexBuffer9* b=nullptr;UINT o=0,s=0;
        raw->GetVertexShader(&v);raw->GetPixelShader(&p);raw->GetVertexDeclaration(&d);raw->GetStreamSource(0,&b,&o,&s);
        raw->SetVertexShader(nullptr);raw->SetPixelShader(nullptr);raw->SetFVF(D3DFVF_XYZ);
        raw->SetRenderState(D3DRS_ZWRITEENABLE,0);raw->SetRenderState(D3DRS_COLORWRITEENABLE,15);
        const float tri[9]={};raw->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,tri,12);
        raw->SetRenderState(D3DRS_ZWRITEENABLE,rs[D3DRS_ZWRITEENABLE]);raw->SetRenderState(D3DRS_COLORWRITEENABLE,rs[D3DRS_COLORWRITEENABLE]);
        if(d)raw->SetVertexDeclaration(d);
        raw->SetVertexShader(v);raw->SetPixelShader(p);raw->SetStreamSource(0,b,o,s);
        if(v)v->Release();if(p)p->Release();if(d)d->Release();if(b)b->Release();
    }
    // Remix reads texture coordinates from the first TEXCOORD output; move the real ones there.
    IDirect3DVertexShader9* uvShader(){
        auto it=patched.find(vs);if(it!=patched.end())return it->second;
        IDirect3DVertexShader9* n=nullptr;auto c=vsCode.find(vs);
        if(c!=vsCode.end()&&c->second.t[0]==0xfffe0300){
            auto t=c->second.t;auto f=trace(t);const Flow::Dcl*first=nullptr,*uv=nullptr;
            for(auto&d:f.outs)if(d.usage==5){if(d.index==0)first=&d;if(!uv&&d.reg<16&&f.out[d.reg][0]==1&&f.out[d.reg][1]==1)uv=&d;}
            const bool swap=uv&&uv!=first;const int vx=constReg(t,"VIEW_XFORM");
            if(swap){t[uv->at]&=~(15u<<16);if(first)t[first->at]=(t[first->at]&~(15u<<16))|((DWORD)uv->index<<16);}
            int smooth=smoothN?addNormal(t,vx):0;if(logFile&&smooth<0)fprintf(logFile,"no smooth normal vs=%u (%d)\n",c->second.id,smooth);
            if(swap||smooth>0){
                ULONG b=refs();if(FAILED(raw->CreateVertexShader(t.data(),&n))){n=nullptr;if(logFile)fprintf(logFile,"patched shader refused vs=%u\n",c->second.id);}owned+=(int)(refs()-b);
            }
            if(logFile&&!uv)fprintf(logFile,"no uv output vs=%u\n",c->second.id);
        }
        return patched[vs]=n;
    }
    // Slot of the texture that supplies surface colour, or -1.
    int colorSlot(){
        auto it=colorSlots.find(ps);
        if(it==colorSlots.end()){unsigned a=0,b=0;auto c=psCode.find(ps);
            if(c!=psCode.end()){auto f=trace(c->second.t);for(int i=0;i<3;i++){a|=f.col[0][i];b|=f.col[1][i];}}
            it=colorSlots.emplace(ps,std::make_pair(a,b)).first;}
        unsigned m=it->second.first&~it->second.second;if(!m)m=it->second.first;
        int best=-1;UINT area=0;
        for(int i=0;i<16;i++)if((m>>i&1)&&tex[i]&&tex[i]->GetType()==D3DRTYPE_TEXTURE){
            D3DSURFACE_DESC q={};((IDirect3DTexture9*)tex[i])->GetLevelDesc(0,&q);
            if(q.Width*q.Height>area&&!(q.Usage&D3DUSAGE_RENDERTARGET)){area=q.Width*q.Height;best=i;}}
        return best;
    }
    // ---- the game's own lamps ----
    // Each deferred light draw carries the lamp's eye-space position, volume and colour. They are turned into
    // world-space lights, remembered while off screen, and handed to Remix as ordinary D3D9 lights.
    struct LightRegs{int xf=-1,pos=-1;};struct ColorRegs{int color=-1,gain=-1;};
    std::unordered_map<void*,LightRegs> lightPS;std::unordered_map<void*,ColorRegs> lightVS;
    struct Lamp{float p[3],d[3],col[3],range,phi;bool spot;unsigned seen,missed;float box,ex[3][5];float k;int kind;};float gains[3]={1,1,1};bool lampBox=true;
    // Window beams aimed by hand (ini): only at the surfaces they reach within their range. Others are trimmed automatically.
    struct Aim{float v[11];bool at;};std::vector<Aim> aims;
    const float* aimed(const float*p)const{for(auto&b:aims)if(fabsf(b.v[0]-p[0])<20&&fabsf(b.v[1]-p[1])<20&&fabsf(b.v[2]-p[2])<20)return b.v+3;return nullptr;}
    // Measured corrections: [lamps] l1=x,y,z,r,g,b multiplies the light of the lamp at that place. solo=x,y,z (tests) sends one lamp only, solo=0,0,0 none.
    struct Fix{float p[3],g[3];};std::vector<Fix> fixes;float solo[3]={};bool soloOn=false;
    static bool near3(const float*a,const float*b){return fabsf(a[0]-b[0])<4&&fabsf(a[1]-b[1])<4&&fabsf(a[2]-b[2])<4;}
    const float* fixOf(const float*p)const{for(auto&f:fixes)if(near3(f.p,p))return f.g;return nullptr;}
    void readFixes(){
        fixes.clear();for(int i=1;i<400;i++){char k[16],t[160]={};sprintf_s(k,"l%d",i);GetPrivateProfileStringA("lamps",k,"",t,sizeof t,iniPath);Fix f;
            if(sscanf(t,"%f,%f,%f,%f,%f,%f",f.p,f.p+1,f.p+2,f.g,f.g+1,f.g+2)!=6)break;for(float&x:f.g)x=std::isfinite(x)?std::min(1000.f,std::max(0.f,x)):1;fixes.push_back(f);}
        char t[96]={};GetPrivateProfileStringA("filter","solo","",t,sizeof t,iniPath);soloOn=sscanf(t,"%f,%f,%f",solo,solo+1,solo+2)==3;
    }
    std::vector<Lamp> lamps;float pc[224][4]={};size_t fed=0;unsigned lampDraws=0,lampBad=0;float lampScale=1,lampCap=2,spotCap=20;bool useLamps=true;
    // Test aid (obj_log=1): which objects appear or vanish from one frame to the next.
    bool objLog=false;std::map<std::array<float,6>,unsigned> objNow,objOld;unsigned objLines=0;
    void noteObject(INT base,UINT start,UINT prims,const D3DMATRIX&m){if(objLog)++objNow[{(float)base,(float)start,(float)prims,m._41,m._42,m._43}];}
    void diffObjects(){
        if(!objLog){objNow.clear();objOld.clear();objLines=0;return;}
        if(logFile&&!objOld.empty()&&objLines<400){
            for(auto&o:objOld){auto i=objNow.find(o.first);if(i==objNow.end()||i->second<o.second){++objLines;fprintf(logFile,"  obj- f=%u start=%.0f tris=%.0f at %.1f %.1f %.1f\n",frame,o.first[1],o.first[2],o.first[3],o.first[4],o.first[5]);}}
            for(auto&o:objNow){auto i=objOld.find(o.first);if(i==objOld.end()||i->second<o.second){++objLines;fprintf(logFile,"  obj+ f=%u start=%.0f tris=%.0f at %.1f %.1f %.1f\n",frame,o.first[1],o.first[2],o.first[3],o.first[4],o.first[5]);}}
            fflush(logFile);}
        objOld.swap(objNow);objNow.clear();
    }
    bool lampRepeat=true,lampFreeze=false;int lampFrom=0,lampTo=999; // the last three are for tests
    void readLamp(){
        if(lampFreeze||!haveCam||!rs[D3DRS_ALPHABLENDENABLE])return;
        auto a=lightPS.find(ps);
        if(a==lightPS.end()){LightRegs g;auto k=psCode.find(ps);
            if(k!=psCode.end()){g.pos=constReg(k->second.t,"LIGHT_POS_ES");g.xf=constReg(k->second.t,"LIGHT_XFORM_ES");}
            a=lightPS.emplace(ps,g).first;}
        if(a->second.pos<0||a->second.xf<0||a->second.pos>=224||a->second.xf>220)return;
        auto b=lightVS.find(vs);
        if(b==lightVS.end()){ColorRegs g;auto k=vsCode.find(vs);
            if(k!=vsCode.end()){g.color=constReg(k->second.t,"LIGHT_COLOR");g.gain=constReg(k->second.t,"f_pp_lights_intensity");}
            b=lightVS.emplace(vs,g).first;}
        if(b->second.color<0)return;
        ++lampDraws;
        const float*x=pc[a->second.xf],*e=pc[a->second.pos],*q=c[b->second.color];
        Lamp l={};
        {auto k=psCode.find(ps);l.spot=k!=psCode.end()&&constReg(k->second.t,"CONST")-a->second.xf>=4;} // 4 rows = cone, 3 = sphere
        const float*axis=l.spot?x+12:x;float ax=sqrtf(dot(axis,axis)),side=sqrtf(dot(x,x));
        if(!(ax>1e-6f&&side>1e-6f)){++lampBad;return;}
        l.range=1/ax;if(l.spot)l.phi=std::min(2*atanf(ax/side),2.9f);
        float gain=b->second.gain>=0?c[b->second.gain][0]:1;
        for(int i=0;i<3;i++)l.col[i]=powf(std::max(0.f,q[i]*q[3]),2.2f)*gain;
        const float f=-proj._34; // the game's eye space looks down -z
        float t[3]={e[0]-view._41,e[1]-view._42,f*e[2]-view._43},n[3]={axis[0]/ax,axis[1]/ax,f*axis[2]/ax};
        for(int i=0;i<3;i++){l.p[i]=view.m[i][0]*t[0]+view.m[i][1]*t[1]+view.m[i][2]*t[2];l.d[i]=view.m[i][0]*n[0]+view.m[i][1]*n[1]+view.m[i][2]*n[2];
            if(!std::isfinite(l.p[i])||!std::isfinite(l.col[i])){++lampBad;return;}}
        if(!std::isfinite(l.range)||l.range>20000||l.col[0]+l.col[1]+l.col[2]<=1e-5f){++lampBad;return;}
        if(lampLog){auto k=psCode.find(ps);int br=k==psCode.end()?-1:constReg(k->second.t,"CONST");if(br>=0&&br+3<=224)for(int r=0;r<3;r++){
            const float*w=pc[br+r];float g=sqrtf(dot(w,w)),b=w[0]*e[0]+w[1]*e[1]+w[2]*e[2]+w[3],h[3]={w[0]/g,w[1]/g,f*w[2]/g};
            for(int i=0;i<3;i++)l.ex[r][i]=view.m[i][0]*h[0]+view.m[i][1]*h[1]+view.m[i][2]*h[2];l.ex[r][3]=(1+b)/g;l.ex[r][4]=(1-b)/g;}}
        // The game also cuts every lamp off at a box. If a round lamp hangs right under one side of it (a ceiling, say),
        // no light passes that side: make it a very wide spotlight facing away from it.
        if(lampBox&&!l.spot){auto k=psCode.find(ps);int br=k==psCode.end()?-1:constReg(k->second.t,"CONST");
            if(br>=0&&br+3<=224){float best=.35f*l.range;for(int r=0;r<3;r++){const float*w=pc[br+r];float g=sqrtf(dot(w,w)),b=w[0]*e[0]+w[1]*e[1]+w[2]*e[2]+w[3];if(!(g>1e-7f)||!(fabsf(b)<1))continue;
                for(int side=-1;side<=1;side+=2){float d=(1-side*b)/g;if(d<best){best=d;float h[3]={-side*w[0]/g,-side*w[1]/g,-side*f*w[2]/g};l.spot=true;l.phi=2.9f;l.box=d;
                    for(int i=0;i<3;i++)l.d[i]=view.m[i][0]*h[0]+view.m[i][1]*h[1]+view.m[i][2]*h[2];}}}}
            if(l.spot&&!(std::isfinite(l.d[0])&&std::isfinite(l.d[1])&&std::isfinite(l.d[2]))){++lampBad;return;}}
        // The game fades lamps on the screen scale, Remix by distance squared in real light. k = the strength that fits best where the
        // lamp matters: mean of x*x*fade(x)^2.2 (x = distance / range). Kind 0 round, 1 fading spot, 2 a beam that does not fade (windows).
        l.kind=0;l.k=.055f;if(l.spot&&!l.box){auto k=psCode.find(ps);int pr=k==psCode.end()?-1:constReg(k->second.t,"s_prj",3);l.kind=1;l.k=.008f;
            if(pr>=0&&pr<16&&tex[pr]){auto&x=miniTex(tex[pr]);if(x.ok){float sum=0;int n=0;for(int i=0;i<MG;i++){float d=(i+.5f)/MG;if(d<.1f||d>.5f)continue;sum+=d*d*powf(std::max(0.f,x.s.p[MG/2][i][3]),8.8f);n++;}
                l.k=std::max(.001f,sum/std::max(1,n));if(x.s.p[MG/2][MG*3/4][3]>.9f)l.kind=2;
                if(l.kind==2){double v=0;int m=0;for(int y=0;y<MG;y++)for(int i=0;i<MG;i++){float a=(i+.5f)/MG-.5f,b=(y+.5f)/MG-.5f;if(a*a+b*b>.16f)continue;auto q=x.s.p[y][i];v+=powf((q[0]+q[1]+q[2])/3,2.2f);m++;}
                    l.k=.45f*(float)(v/std::max(1,m));}}}}
        // Remix light goes on for ever, the game's stops at its range. A window beam slants down to the floor: drop the flat upper part
        // of its cone, which would only reach the floor (170 below the eye) beyond that range and light far walls instead.
        const float*aim=l.kind==2?aimed(l.p):nullptr;
        if(aim){memcpy(l.d,aim,12);l.phi=aim[3];if(((const Aim*)(aim-3))->at){memcpy(l.p,aim+4,12);l.k*=aim[7];}}
        else if(l.kind==2&&l.d[1]<-.05f&&-l.d[1]<.77f*sqrtf(dot(l.d,l.d))){ // slanted ones only: ceiling lamps keep their cone
            float eyeY=-(view.m[1][0]*view._41+view.m[1][1]*view._42+view.m[1][2]*view._43),drop=l.p[1]-(eyeY-170);
            if(drop>40&&drop<l.range){float least=asinf(drop/l.range),pitch=asinf(std::min(1.f,-l.d[1]/sqrtf(dot(l.d,l.d)))),up=pitch-l.phi/2,low=std::min(pitch+l.phi/2,1.5f);
                if(up<least&&low>least+.15f){float np=(low+least)/2,flat=sqrtf(l.d[0]*l.d[0]+l.d[2]*l.d[2]);if(flat>1e-4f){l.d[0]*=cosf(np)/flat;l.d[2]*=cosf(np)/flat;l.d[1]=-sinf(np);l.phi=low-least;}}}}
        l.seen=frame;
        for(auto&o:lamps){
            if(o.spot!=l.spot||fabsf(o.range/l.range-1)>.05f)continue;
            float s=0,turn=l.spot?dot(o.d,l.d):1;for(int i=0;i<3;i++)s+=(o.p[i]-l.p[i])*(o.p[i]-l.p[i]);
            if(o.seen==frame&&!(s<1&&turn>.999f))continue;
            if(s>30*30||turn<.5f)continue;
            // Keep the first position for tiny differences, so rounding noise does not make a new light each frame.
            if(s<2*2&&turn>.9995f){memcpy(l.p,o.p,sizeof l.p);memcpy(l.d,o.d,sizeof l.d);l.range=o.range;l.phi=o.phi;}
            o=l;return;
        }
        if(lamps.size()<256){lamps.push_back(l);hang(l);}
    }
    // The flashlight is no lamp: the game paints it over the finished picture with special versions of its ambient
    // shader (CONST_103 = beam colour, 1/range). Rebuild it as a spotlight held just beside the camera.
    std::unordered_map<void*,int> flashPS;float flash[4]={};unsigned flashSeen=0;bool flashOn=false;
    float flashScale=1,flashCone=50;
    void readFlash(){
        auto a=flashPS.find(ps);
        if(a==flashPS.end()){int g=-1;auto k=psCode.find(ps);
            if(k!=psCode.end()&&constReg(k->second.t,"s_flashlight",3)>=0)g=constReg(k->second.t,"CONST_103");
            a=flashPS.emplace(ps,g).first;}
        if(a->second<0||a->second>=224)return;
        const float*q=pc[a->second];for(int i=0;i<4;i++)if(!std::isfinite(q[i]))return;
        if(q[0]+q[1]+q[2]>1e-4f&&q[3]>1e-6f){memcpy(flash,q,sizeof flash);flashSeen=frame+1;}
    }
    bool flashLamp(Lamp&l){
        flashOn=flashSeen&&frame-flashSeen<=1;if(!flashOn||!useLamps)return false;
        const float f=proj._34;
        const float t[3]={12-view._41,-12-view._42,f*5-view._43};
        l={};l.spot=true;l.phi=flashCone*3.14159265f/180;l.range=std::min(1/flash[3],5000.f);
        for(int i=0;i<3;i++){l.p[i]=view.m[i][0]*t[0]+view.m[i][1]*t[1]+view.m[i][2]*t[2];l.d[i]=view.m[i][2]*f;l.col[i]=std::max(0.f,flash[i])*flashScale/std::max(lampScale,1e-3f);}
        return true;
    }
    // Drop lamps that should have been drawn but were not (switched off), and far ones.
    void ageLamps(){
        if(lampFreeze||!haveCam)return;float eye[3];
        for(int i=0;i<3;i++)eye[i]=-(view.m[i][0]*view._41+view.m[i][1]*view._42+view.m[i][2]*view._43);
        for(size_t i=0;i<lamps.size();){auto&l=lamps[i];bool drop=false;
            if(l.seen==frame)l.missed=0;else{
                float far2=0;for(int k=0;k<3;k++)far2+=(l.p[k]-eye[k])*(l.p[k]-eye[k]);
                // Lamps behind walls are not drawn either, so only trust a missing draw when we stand inside the light itself.
                float along=0;for(int k=0;k<3;k++)along+=(eye[k]-l.p[k])*l.d[k];
                bool inside=far2<l.range*l.range*.6f&&(!l.spot||along>sqrtf(far2)*cosf(l.phi*.4f));
                l.missed=inside?l.missed+1:0;
                drop=l.missed>60||far2>8000.f*8000.f;}
            if(drop){lamps[i]=lamps.back();lamps.pop_back();}else i++;}
        // Nearest first: with few world draws in view, only the farthest lamps can miss their turn.
        auto away=[&](const Lamp&l){float s=0;for(int k=0;k<3;k++)s+=(l.p[k]-eye[k])*(l.p[k]-eye[k]);return s;};
        std::sort(lamps.begin(),lamps.end(),[&](const Lamp&a,const Lamp&b){return away(a)<away(b);});
    }
    bool slotOn[8]={};
    // D3D9 allows 8 lights at a time and Remix collects them at each draw, so send 8 more with every draw.
    void feedLamps(){
        if(!useLamps)return;
        const size_t total=lamps.size()+1,batches=(total+7)/8;
        // Remix skips some draws, and with them the lights set for that draw, so keep going round; it ignores repeats.
        size_t at=fed;if(fed>=total){if(!lampRepeat||batches<2)return;at=(fed/8%batches)*8;}
        Lamp fl;const bool haveFl=flashLamp(fl);
        for(DWORD i=0;i<8;i++){
            D3DLIGHT9 g={};g.Type=D3DLIGHT_POINT;g.Range=1;g.Direction.z=1;
            const Lamp*use=nullptr;Lamp moved;if(at<total){use=at?&lamps[at-1]:haveFl?&fl:nullptr;if(at&&((int)at<=lampFrom||(int)at>lampTo))use=nullptr;if(soloOn&&use&&(use==&fl||!near3(use->p,solo)))use=nullptr;}++at;++fed;
            // Unused slots must be off: Remix divides by the brightness, so a black light turns into a broken one (0/0).
            if(!use){if(slotOn[i]){raw->LightEnable(i,FALSE);slotOn[i]=false;}continue;}
            if(use){const bool torch=use==&fl;moved=*use;if(!torch)place(moved);auto&l=moved;
                float top=std::max(l.col[0],std::max(l.col[1],l.col[2]));
                g.Type=l.spot?D3DLIGHT_SPOT:D3DLIGHT_POINT;float rgb[3]={l.col[0]/top,l.col[1]/top,l.col[2]/top},more=1;
                if(const float*x=torch||soloOn?nullptr:fixOf(use->p)){for(int c=0;c<3;c++)rgb[c]*=x[c];more=std::max(rgb[0],std::max(rgb[1],rgb[2]));if(more>1e-6f)for(float&c:rgb)c/=more;}
                g.Diffuse={rgb[0],rgb[1],rgb[2],1};
                g.Position={l.p[0],l.p[1],l.p[2]};
                if(l.spot){g.Direction={l.d[0],l.d[1],l.d[2]};g.Phi=l.phi;g.Theta=l.phi*.6f;g.Falloff=1;}
                // Remix derives brightness from range squared and its light never stops at a fixed distance, the game's does.
                // Tiny, extremely strong bulbs would flood the room, so the strength counted here is capped.
g.Range=l.range*sqrtf(torch?top*lampScale:std::min(top,use->spot?spotCap:lampCap)*lampScale*use->k*25.5f*gains[use->kind]*more);
            }
            if(use&&!(g.Range>0)){raw->LightEnable(i,FALSE);slotOn[i]=false;continue;} // switched off by its correction
            raw->SetLight(i,&g);raw->LightEnable(i,TRUE);slotOn[i]=true;
        }
    }
    // Part of the F7 recording: the real triangles of a world object, to look for surfaces lying on top of each other.
    void dumpGeometry(D3DPRIMITIVETYPE t,INT base,UINT start,UINT prims,const D3DMATRIX&m){
        FILE*f=nullptr;char path[MAX_PATH];sprintf_s(path,"%s\\geo.txt",dumpDir);fopen_s(&f,path,geoFrame==frame?"a":"w");geoFrame=frame;if(!f)return;
        fprintf(f,"obj draw=%u cull=%lu atest=%lu blend=%lu type=%d vs=%u ps=%u color=%p m=",draws,rs[D3DRS_CULLMODE],rs[D3DRS_ALPHATESTENABLE],rs[D3DRS_ALPHABLENDENABLE],t,vsCode[vs].id,psCode[ps].id,tex[std::max(0,colorSlot())]);
        for(int i=0;i<4;i++)for(int j=0;j<3;j++)fprintf(f,"%.4f,",m.m[i][j]);
        UINT n=t==D3DPT_TRIANGLELIST?prims*3:prims+2;D3DINDEXBUFFER_DESC d={};void*q=nullptr,*v=nullptr;
        if(ib&&n<=3000&&SUCCEEDED(ib->GetDesc(&d))&&d.Format==D3DFMT_INDEX16&&SUCCEEDED(ib->Lock(start*2,n*2,&q,D3DLOCK_READONLY))&&q){
            std::vector<unsigned short> ix((unsigned short*)q,(unsigned short*)q+n);ib->Unlock();
            unsigned lo=65535,hi=0;for(auto x:ix){lo=std::min(lo,(unsigned)x);hi=std::max(hi,(unsigned)x);}
            UINT sz=(hi-lo)*vbStride+8;
            if(vb&&SUCCEEDED(vb->Lock(vbOffset+(base+(INT)lo)*vbStride,sz,&v,D3DLOCK_READONLY))&&v){
                fprintf(f," v=");for(auto x:ix){short z[4];memcpy(z,(char*)v+(x-lo)*vbStride,8);fprintf(f,"%d,%d,%d,%d;",z[0],z[1],z[2],z[3]);}
                vb->Unlock();}
        }
        fputc('\n',f);fclose(f);
    }
    unsigned geoFrame=~0u;
    // Part of the F7 recording: the textures, constants and tints of a world draw.
    std::unordered_set<void*> texSaved;
    void saveTexture(IDirect3DBaseTexture9*b){
        if(!b||b->GetType()!=D3DRTYPE_TEXTURE||!texSaved.insert(b).second)return;
        auto x=(IDirect3DTexture9*)b;D3DSURFACE_DESC q={};x->GetLevelDesc(0,&q);DWORD n=x->GetLevelCount(),l=0; // full size: its hash is the name Remix gives the texture
        x->GetLevelDesc(l,&q);D3DLOCKED_RECT r={};HRESULT h=x->LockRect(l,&r,nullptr,D3DLOCK_READONLY);
        char p[MAX_PATH];sprintf_s(p,"%s\\tex_%p.raw",dumpDir,b);FILE*f=nullptr;fopen_s(&f,p,"wb");if(!f)return;
        bool dxt=(q.Format>>24)!=0;UINT rows=dxt?(q.Height+3)/4:q.Height;
        fprintf(f,"%u %u %08x %d %u %u pool=%d usage=%lu levels=%lu hr=%08lx\n",q.Width,q.Height,q.Format,(int)r.Pitch,rows,l,q.Pool,q.Usage,n,h);
        if(SUCCEEDED(h)&&r.pBits){fwrite(r.pBits,1,r.Pitch*rows,f);x->UnlockRect(l);}fclose(f);
    }
    void dumpMaterial(const DrawKey&k){
        if(geoFrame!=frame)texSaved.clear();
        FILE*f=nullptr;char path[MAX_PATH];sprintf_s(path,"%s\\mats.txt",dumpDir);fopen_s(&f,path,matFrame==frame?"a":"w");matFrame=frame;if(!f)return;
        fprintf(f,"mat draw=%u vs=%u ps=%u slot=%d tris=%u",draws,vsCode[vs].id,psCode[ps].id,colorSlot(),k.count);
        for(int i=0;i<16;i++)if(tex[i]){fprintf(f," t%d=%p",i,tex[i]);saveTexture(tex[i]);}
        fprintf(f,"\n pc");for(int i=0;i<16;i++)fprintf(f," %.6g,%.6g,%.6g,%.6g",pc[i][0],pc[i][1],pc[i][2],pc[i][3]);
        fprintf(f,"\n inst");UINT n=st[2].b?std::min(64u,(UINT)(st[0].freq&0x3fffffff)):0;void*v=nullptr;
        for(UINT i=0;i<n&&st[2].stride>=64;i++)if(SUCCEEDED(st[2].b->Lock(st[2].off+i*st[2].stride+48,16,&v,D3DLOCK_READONLY))&&v){float*q=(float*)v;fprintf(f," %.4g,%.4g,%.4g,%.4g",q[0],q[1],q[2],q[3]);st[2].b->Unlock();}
        fprintf(f,"\n vcol");int at=-1;IDirect3DVertexDeclaration9*d=nullptr;D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH+1];UINT m=MAXD3DDECLLENGTH+1;
        if(SUCCEEDED(raw->GetVertexDeclaration(&d))&&d){if(SUCCEEDED(d->GetDeclaration(e,&m)))for(UINT i=0;i<m&&e[i].Stream!=0xff;i++)if(e[i].Stream==0&&e[i].Usage==D3DDECLUSAGE_COLOR&&e[i].UsageIndex==0)at=e[i].Offset;d->Release();}
        if(at>=0&&vb&&ib&&SUCCEEDED(ib->Lock(k.start*2,std::min(600u,k.count*3)*2,&v,D3DLOCK_READONLY))&&v){
            std::vector<unsigned short> ix((unsigned short*)v,(unsigned short*)v+std::min(600u,k.count*3));ib->Unlock();std::unordered_set<unsigned> done;
            for(auto x:ix)if(done.size()<40&&done.insert(x).second&&SUCCEEDED(vb->Lock(vbOffset+(k.base+(INT)x)*vbStride+at,4,&v,D3DLOCK_READONLY))&&v){fprintf(f," %08x",*(unsigned*)v);vb->Unlock();}
        }
        fputc('\n',f);fclose(f);
    }
    unsigned matFrame=~0u;
    bool instanceMatrix(UINT at,D3DMATRIX&m){
        float f[12];bool ok=false;
        {std::lock_guard<std::mutex> g(vbLock);auto i=vbCopies.find(st[2].b);
         if(i!=vbCopies.end()){if(at+48<=i->second.data.size()){memcpy(f,i->second.data.data()+at,48);ok=true;}else return false;}}
        if(!ok){void*p=nullptr;if(!st[2].b||FAILED(st[2].b->Lock(at,48,&p,D3DLOCK_READONLY))||!p)return false;memcpy(f,p,48);st[2].b->Unlock();}
        for(float x:f)if(!std::isfinite(x))return false;
        float a=dot(f,f),b=dot(f+4,f+4),c=dot(f+8,f+8);if(a<1e-6f||b<1e-6f||c<1e-6f)return false;
        m={};for(int row=0;row<3;row++)for(int col=0;col<4;col++)m.m[col][row]=f[row*4+col];m._44=1;return true;
    }
    // ---- colours: see material.inc ----
    struct SmallTex{Small s;bool ok=false;unsigned id=0,tries=0,next=0;};
    std::unordered_map<void*,SmallTex> smalls;unsigned texIds=0;
    struct Paint{int slot;float tint[3];bool vertexColour,ok;float err;bool flat=false;int cut=-1;float scale=1;IDirect3DTexture9*own=nullptr;bool later=false;};
    std::unordered_map<unsigned long long,Paint> paints;unsigned painted=0,paintFail=0;bool tints=true;
    int stageMode=-1;
    void newTexture(void*p){smalls.erase(p);}
    SmallTex& miniTex(IDirect3DBaseTexture9*b){
        auto&x=smalls[b];if(!x.id)x.id=++texIds;
        // An empty texture may still be waiting for its picture, so look again a few times.
        if(!x.ok&&x.tries<6&&frame>=x.next){x.tries++;x.next=frame+30*x.tries;
            if(b->GetType()!=D3DRTYPE_TEXTURE)x.tries=6;
            else if(shrink((IDirect3DTexture9*)b,x.s)){x.ok=x.s.mean[0]+x.s.mean[1]+x.s.mean[2]+x.s.mean[3]>.004f;if(x.ok)x.id=++texIds;}}
        return x;
    }
    // Average alpha of the vertex colours, for the few shaders that use it as a brightness. 1 for all others.
    UINT nowStart=0,nowPrims=0;INT nowBase=0;std::unordered_map<unsigned,bool> alphaVS;std::map<std::tuple<void*,UINT,UINT,INT>,float> alphas;
    float vertexAlpha(){
        auto c=vsCode.find(vs);if(c==vsCode.end())return 1;auto a=alphaVS.find(c->second.id);
        if(a==alphaVS.end()){char k[16];colourOutputs(c->second.t,k);bool any=false;for(char x:k)any|=x==3;a=alphaVS.emplace(c->second.id,any).first;}
        if(!a->second)return 1;auto key=std::make_tuple((void*)vb,vbOffset,nowStart,nowBase);auto f=alphas.find(key);if(f!=alphas.end())return f->second;
        float r=1;int at=-1;IDirect3DVertexDeclaration9*d=nullptr;D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH+1];UINT m=MAXD3DDECLLENGTH+1;void*v=nullptr;
        if(SUCCEEDED(raw->GetVertexDeclaration(&d))&&d){if(SUCCEEDED(d->GetDeclaration(e,&m)))for(UINT i=0;i<m&&e[i].Stream!=0xff;i++)if(e[i].Stream==0&&e[i].Usage==D3DDECLUSAGE_COLOR&&e[i].UsageIndex==0)at=e[i].Offset;d->Release();}
        UINT n=std::min(600u,nowPrims*3);if(at>=0&&vb&&ib&&SUCCEEDED(ib->Lock(nowStart*2,n*2,&v,D3DLOCK_READONLY))&&v){
            std::vector<unsigned short> ix((unsigned short*)v,(unsigned short*)v+n);ib->Unlock();unsigned lo=65535,hi=0;for(auto x:ix){lo=std::min(lo,(unsigned)x);hi=std::max(hi,(unsigned)x);}
            if(SUCCEEDED(vb->Lock(vbOffset+(nowBase+(INT)lo)*vbStride+at,(hi-lo)*vbStride+4,&v,D3DLOCK_READONLY))&&v){float sum=0;for(auto x:ix)sum+=((unsigned char*)v)[(x-lo)*vbStride+3];vb->Unlock();r=sum/(255.f*n);}}
        if(alphas.size()>4000)alphas.clear();return alphas[key]=r;
    }
    // Some surfaces are coloured only in parts (a bed: brown cover, white sheet, wood), which no single tint can show.
    // For those, run the game's shader over the whole picture once and give Remix the finished result.
    std::unordered_map<unsigned long long,IDirect3DTexture9*> bakes;std::unordered_map<unsigned long long,IDirect3DTexture9*> sameBake;size_t bakeBytes=0;unsigned bakeFrame=~0u;bool bakeOn=true;
    static unsigned long long nameOf(IDirect3DTexture9*x){D3DSURFACE_DESC q={};D3DLOCKED_RECT r={};if(FAILED(x->GetLevelDesc(0,&q))||FAILED(x->LockRect(0,&r,nullptr,D3DLOCK_READONLY))||!r.pBits)return 0;
        const bool dxt=(q.Format>>24)!=0;auto h=XXH3_64bits(r.pBits,(size_t)r.Pitch*(dxt?(q.Height+3)/4:q.Height));x->UnlockRect(0);return h;}
    float leafPale=.45f,leafBright=1.35f;
    bool leaf(int slot,int){if(slot<0||(leafPale<=0&&leafBright==1)||materialGroup()!=1)return false;auto&x=miniTex(tex[slot]);return x.ok&&x.s.mean[1]>x.s.mean[0]*.98f&&x.s.mean[1]>x.s.mean[2]*1.15f;}
    IDirect3DTexture9* bake(ShaderIn&in,int slot,const float tint[3],bool green=false){
        unsigned can=directSamplers(*in.code,in.uv);Picture pic[16];static Small s[16];if(!picture((IDirect3DTexture9*)tex[slot],512,pic[slot]))return nullptr;
        const UINT w=pic[slot].w,h=pic[slot].h;if(w<MG||h<MG||w%MG||h%MG)return nullptr;auto keep=in;
        for(int i=0;i<16;i++)if(in.tex[i]){if((can>>i&1)&&i!=slot&&!picture((IDirect3DTexture9*)tex[i],512,pic[i]))return nullptr;
            if(!(can>>i&1)&&i!=slot){s[i]=*in.tex[i];for(auto&y:s[i].p)for(auto&x:y)memcpy(x,s[i].mean,16);}else memcpy(s[i].mean,in.tex[i]->mean,16);in.tex[i]=&s[i];}
        std::vector<float> o(w*h*4);static float out[MG*MG][3];bool ok=true;
        for(UINT by=0;by<h&&ok;by+=MG)for(UINT bx=0;bx<w&&ok;bx+=MG){
            for(int i=0;i<16;i++)if(pic[i].w)for(int y=0;y<MG;y++)for(int x=0;x<MG;x++)memcpy(s[i].p[y][x],&pic[i].p[((by+y)*pic[i].h/h*pic[i].w+(bx+x)*pic[i].w/w)*4],16);
            ok=shade(in,out);for(int y=0;y<MG;y++)for(int x=0;x<MG;x++){auto t=&o[((by+y)*w+bx+x)*4];memcpy(t,out[y*MG+x],12);t[3]=pic[slot].p[((by+y)*w+bx+x)*4+3];}}
        in=keep;if(!ok)return nullptr;
        if(green)for(size_t i=0;i<o.size();i+=4){float g=o[i]*.3f+o[i+1]*.59f+o[i+2]*.11f;const float warm[3]={1.1f,1,.92f};for(int c=0;c<3;c++)o[i+c]=std::min(.92f,(o[i+c]+(g-o[i+c])*leafPale)*leafBright*warm[c]);}
        IDirect3DTexture9*n=nullptr;UINT lv=1;while((w>>lv)&&(h>>lv))lv++;ULONG b=refs();if(FAILED(raw->CreateTexture(w,h,lv,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&n,nullptr)))return nullptr;owned+=(int)(refs()-b);
        for(UINT l=0,W=w,H=h;l<lv;l++){D3DLOCKED_RECT r={};if(FAILED(n->LockRect(l,&r,nullptr,0))||!r.pBits)break;
            for(UINT y=0;y<H;y++)for(UINT x=0;x<W;x++){auto t=&o[(y*W+x)*4];auto d=(unsigned char*)r.pBits+y*r.Pitch+x*4;auto u=[](float f){return (unsigned char)(std::min(1.f,std::max(0.f,f))*255+.5f);};d[0]=u(t[2]);d[1]=u(t[1]);d[2]=u(t[0]);d[3]=u(t[3]);}
            n->UnlockRect(l);std::vector<float> half((W/2)*(H/2)*4);for(UINT y=0;y<H/2;y++)for(UINT x=0;x<W/2;x++)for(int c=0;c<4;c++)half[(y*(W/2)+x)*4+c]=(o[(2*y*W+2*x)*4+c]+o[(2*y*W+2*x+1)*4+c]+o[((2*y+1)*W+2*x)*4+c]+o[((2*y+1)*W+2*x+1)*4+c])/4;
            o.swap(half);W/=2;H/=2;}
        const auto id=nameOf(n);auto twin=sameBake.find(id);
        if(twin!=sameBake.end()){b=refs();n->Release();owned-=(int)(b-refs());twin->second->AddRef();return twin->second;}
        sameBake[id]=n;bakeBytes+=w*h*16/3;
        if(logFile)fprintf(logFile,"baked ps=%u %ux%u from=%016llX is=%016llX\n",psCode[ps].id,w,h,nameOf((IDirect3DTexture9*)tex[slot]),nameOf(n));
        return n;
    }
    IDirect3DTexture9*whiteTex=nullptr;
    IDirect3DTexture9*white(){
        if(whiteTex)return whiteTex;ULONG b=refs();if(FAILED(raw->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&whiteTex,nullptr))){whiteTex=nullptr;return nullptr;}
        D3DLOCKED_RECT l={};if(SUCCEEDED(whiteTex->LockRect(0,&l,nullptr,0))&&l.pBits){for(int y=0;y<4;y++)memset((char*)l.pBits+y*l.Pitch,255,16);whiteTex->UnlockRect(0);}
        owned+=(int)(refs()-b);return whiteTex;
    }
    int uvIndex(){auto c=vsCode.find(vs);if(c==vsCode.end())return -1;auto it=uvOut.find(vs);if(it!=uvOut.end())return it->second;
        auto f=trace(c->second.t);int r=-1;for(auto&d:f.outs)if(d.usage==5&&d.reg<16&&f.out[d.reg][0]==1&&f.out[d.reg][1]==1){r=d.index;break;}return uvOut[vs]=r;}
    std::unordered_map<void*,int> uvOut;
    // The strongest repeated colour texture of the present shader, or -1. Its scale is left in scales[].
    float scales[16]={};
    int repeated(int uv,float atLeast){
        auto c=psCode.find(ps);if(c==psCode.end()||uv<0)return -1;repeatedSamplers(c->second.t,uv,pc,scales);auto q=colorSlots.find(ps);int best=-1;
        for(int i=0;i<16;i++)if(scales[i]>0&&tex[i]&&(q==colorSlots.end()||q->second.first>>i&1)){auto&x=miniTex(tex[i]);if(x.ok&&!(x.s.mean[2]>x.s.mean[0]+.3f)&&x.s.contrast>atLeast){atLeast=x.s.contrast;best=i;}}
        return best;
    }
    // Glow of a lit lampshade: its pattern, in the cream of the shade's lit part, warmed by the bulb.
    Paint shadeGlowPaint(const Paint&base,const Lamp&l){
        Paint p=base;p.own=nullptr;float cream[3]={1,1,1},top=0;if(base.slot<0||!tex[base.slot])return p;auto&b=miniTex(tex[base.slot]);
        if(b.ok){float n=0,sum[3]={};for(auto&y:b.s.p)for(auto&x:y)top=std::max(top,x[0]+x[1]+x[2]);for(auto&y:b.s.p)for(auto&x:y)if(x[0]+x[1]+x[2]>.85f*top){n++;for(int k=0;k<3;k++)sum[k]+=x[k];}for(int k=0;k<3;k++)cream[k]=sum[k]/std::max(1.f,n);}
        const float m=std::max(1e-3f,std::max(l.col[0],std::max(l.col[1],l.col[2]))),power=powf(std::min(1.f,m*.05f),1/2.2f)*shadeGlow;int k=repeated(uvIndex(),.05f);
        for(int c=0;c<3;c++){float hue=powf(std::max(0.f,l.col[c]/m),1/2.2f);hue=hue*(1-shadeWhite)+shadeWhite;p.tint[c]=(k>=0?cream[c]:base.tint[c])*hue*power;}
        if(k>=0){p.slot=k;p.scale=scales[k];}return p;
    }
    float shadeWhite=.35f;
    const Paint& paint(int slot,const float inst[4]){
        if(smalls.size()>8192)smalls.clear();if(paints.size()>4096)paints.clear();
        unsigned long long h=1469598103934665603ull;auto pcode=psCode.find(ps),vcode=vsCode.find(vs);
        h=mix(h,pcode==psCode.end()?0:pcode->second.id);h=mix(h,vcode==vsCode.end()?0:vcode->second.id);h=mix(h,slot);
        for(int i=0;i<16;i++)h=mix(h,tex[i]?miniTex(tex[i]).id:0);
        for(int i=0;i<3;i++)h=mix(h,(int)(inst[i]*255+.5f));
        auto&used=constUse(pcode==psCode.end()?nullptr:&pcode->second);for(int r:used)for(int k=0;k<4;k++){unsigned v;float q=floorf(pc[r][k]*256+.5f);memcpy(&v,&q,4);h=mix(h,v);}
        // No texture coordinate from the mesh: the vertex shader picks one spot of a palette for the whole object.
        const bool flatUV=pcode!=psCode.end()&&vcode!=vsCode.end()&&uvIndex()<0;float known[16][4];
        if(flatUV){vsKnown(vcode->second.t,c,inst,known);for(auto&v:known)for(float x:v){unsigned b;float q=floorf(x*4096+.5f);memcpy(&b,&q,4);h=mix(h,std::isfinite(x)?b:0x7fc00000u);}}
        const float vAlpha=vertexAlpha();h=mix(h,(int)(vAlpha*32));
        auto it=paints.find(h);if(it!=paints.end()&&!(it->second.later&&bakeFrame!=frame))return it->second;
        Paint r={slot,{1,1,1},false,false,0};
        if(pcode!=psCode.end()&&vcode!=vsCode.end()&&(slot<0||miniTex(tex[slot]).ok)){
            ShaderIn in={};in.code=&pcode->second.t;in.pc=pc;in.uv=uvIndex();char kind[16];colourOutputs(vcode->second.t,kind);
            for(int i=0;i<16;i++)if(tex[i]){auto&x=miniTex(tex[i]);if(x.ok)in.tex[i]=&x.s;}
            auto fill=[&](float vc){for(int i=0;i<16;i++){float*v=in.vary[i];if(kind[i]==3){v[0]=v[1]=0;v[2]=1;v[3]=vAlpha;continue;}if(kind[i]==1)v[0]=v[1]=v[2]=vc,v[3]=1;else if(kind[i]==2)memcpy(v,inst,16);else v[0]=v[1]=0,v[2]=1,v[3]=.5f;}};
            static float full[MG*MG][3],half[MG*MG][3];fill(1);
            if(flatUV||slot<0){
                if(!flatUV)for(auto&v:known)for(float&x:v)x=NAN;
                auto known2=[&](float other){for(int i=0;i<16;i++)for(int k=0;k<4;k++)in.vary[i][k]=std::isfinite(known[i][k])?known[i][k]:other;};
                known2(.5f);if(!flatUV)fill(1);bool a=shade(in,full);known2(.2f);if(!flatUV)fill(1);bool b=a&&shade(in,half);float e=0;for(int k=0;k<3;k++)e+=fabsf(full[0][k]-half[0][k]);
                if(b&&e<.02f&&white()){r.ok=r.flat=true;for(int k=0;k<3;k++)r.tint[k]=full[0][k];}
            }else if(in.uv>=0&&shade(in,full)){
                fill(.5f);double a=0,b=0;if(shade(in,half))for(int i=0;i<MG*MG;i++)for(int k=0;k<3;k++){a+=full[i][k];b+=half[i][k];}
                r.vertexColour=a>0&&b/a<.75;
                unsigned can=directSamplers(pcode->second.t,in.uv)&(colorSlots[ps].first);int best=-1;Paint now=r;
                for(int i=0;i<16;i++)if(i==slot||((can>>i&1)&&in.tex[i])){
                    if(!in.tex[i])continue;double num[3]={},den[3]={},err=0;Paint f=r;f.slot=i;f.ok=true;
                    for(int y=0;y<MG*MG;y++)for(int k=0;k<3;k++){double x=in.tex[i]->p[y/MG][y%MG][k];num[k]+=x*full[y][k];den[k]+=x*x;}
                    for(int k=0;k<3;k++)f.tint[k]=(float)std::min(1.,den[k]>1e-6?num[k]/den[k]:1.);
                    for(int y=0;y<MG*MG;y++)for(int k=0;k<3;k++){double e=in.tex[i]->p[y/MG][y%MG][k]*f.tint[k]-full[y][k];err+=e*e;}
                    f.err=(float)sqrt(err/(MG*MG*3));if(i==slot)now=f;if(best<0||f.err<r.err){r=f;best=i;}
                }
                // Change texture only when the present one is not read plainly, or clearly fits worse. Never lose cut-outs.
                if(now.ok&&((can>>slot&1)&&now.err<r.err*1.2f+.004f||rs[D3DRS_ALPHATESTENABLE]||killRef(pcode->second.t,uvIndex(),pc)>=0))r=now;
                // Carpets: a nearly plain base times a repeated weave. Show the weave, or nothing of the carpet is left.
                if(r.ok&&!rs[D3DRS_ALPHATESTENABLE]&&killRef(pcode->second.t,uvIndex(),pc)<0){
                    int k=repeated(in.uv,std::max(.04f,3*in.tex[r.slot]->contrast));
                    if(k>=0){Small dim=*in.tex[k];for(auto&y:dim.p)for(auto&x:y)for(int c=0;c<3;c++)x[c]*=.5f;auto keep=in.tex[k];in.tex[k]=&dim;fill(1);double was=0,is=0,sum[3]={};
                        const bool ran=shade(in,half);in.tex[k]=keep;for(int i=0;i<MG*MG;i++)for(int c=0;c<3;c++){was+=full[i][c];is+=half[i][c];sum[c]+=full[i][c]/(MG*MG);}
                        if(ran&&was>0&&is/was<.65){r.slot=k;r.scale=scales[k];for(int c=0;c<3;c++)r.tint[c]=(float)std::min(1.,sum[c]/std::max(.02f,keep->mean[c]));}}
                }
            }
        }
        if(slot>=0&&pcode!=psCode.end())r.cut=killRef(pcode->second.t,uvIndex(),pc);
        const bool green=bakeOn&&r.ok&&!r.flat&&leaf(r.slot,r.cut);
        if(bakeOn&&r.ok&&!r.flat&&r.scale==1&&(r.err>.03f||green)&&repeated(uvIndex(),.05f)<0){auto have=bakes.find(h);
            if(have==bakes.end()&&bakeFrame==frame)r.later=true;
            else if(have==bakes.end()&&bakes.size()<4000&&bakeBytes<96u<<20){bakeFrame=frame;ShaderIn in={};in.code=&pcode->second.t;in.pc=pc;in.uv=uvIndex();char kind[16];colourOutputs(vcode->second.t,kind);
                for(int i=0;i<16;i++)if(tex[i]){auto&x=miniTex(tex[i]);if(x.ok)in.tex[i]=&x.s;}
                for(int i=0;i<16;i++){float*v=in.vary[i];if(kind[i]==1)v[0]=v[1]=v[2]=v[3]=1;else if(kind[i]==2)memcpy(v,inst,16);else{v[0]=v[1]=0;v[2]=1;v[3]=kind[i]==3?vAlpha:.5f;}}
                have=bakes.emplace(h,bake(in,r.slot,r.tint,green)).first;}
            if(have!=bakes.end()&&have->second){r.own=have->second;r.tint[0]=r.tint[1]=r.tint[2]=1;}}
        if(logFile&&paintLog&&r.flat)fprintf(logFile,"flat colour %.2f %.2f %.2f\n",r.tint[0],r.tint[1],r.tint[2]);
        if(!r.ok&&slot<0&&white()){r.flat=true;r.tint[0]=r.tint[1]=r.tint[2]=.3f;} // unknown: a dark neutral, not white
        if(r.ok)++painted;else ++paintFail;
        if(logFile&&paintLog)fprintf(logFile,"paint ps=%u vs=%u slot %d->%d tint %.2f %.2f %.2f vcol=%d err=%.3f ok=%d x%.1f\n",pcode==psCode.end()?0:pcode->second.id,vcode==vsCode.end()?0:vcode->second.id,slot,r.slot,r.tint[0],r.tint[1],r.tint[2],r.vertexColour,r.err,r.ok,r.scale);
        return paints[h]=r;
    }
    bool paintLog=false;std::unordered_map<unsigned,std::vector<int>> constUsed;
    const std::vector<int>& constUse(const Code*c){
        static const std::vector<int> none;if(!c)return none;auto it=constUsed.find(c->id);if(it!=constUsed.end())return it->second;
// Follow which constants reach the surface colour. Reflections are ignored, so what only aims those does not count.
        typedef std::bitset<224> Set;auto&t=c->t;static Set r[32][4];for(auto&x:r)for(auto&y:x)y.reset();Set out;std::unordered_set<int> own;unsigned cube=0;
        auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};
        for(size_t i=1;i<t.size();){DWORD op=t[i];WORD q=(WORD)op;if(q==0xffff)break;if(q==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())break;
            const DWORD*a=&t[i+1];i+=1+n;if(q==81){own.insert(a[0]&0x7ff);continue;}if(q==31){if(type(a[1])==10&&(a[0]>>27&15)==3)cube|=1u<<(a[1]&15);continue;}if(n<2)continue;
            Set v[4];if((q==66||q==93||q==95)&&(cube>>(a[2]&15)&1)){}
            else{bool each=q<=5||q==10||q==11||q==12||q==13||q==18||q==19||q==35||q==88;for(size_t k=1;k<n;k++){int ty=type(a[k]),id=a[k]&0x7ff;
                for(int j=0;j<(q==8?3:4);j++){int w=a[k]>>(16+2*j)&3;Set z;if(ty==0&&id<32)z=r[id][w];else if(ty==2&&id<224)z.set(id);else continue;if(each)v[j]|=z;else for(auto&x:v)x|=z;}}}
            int ty=type(a[0]),id=a[0]&0x7ff;for(int j=0;j<4;j++)if(a[0]>>(16+j)&1){if(ty==0&&id<32)r[id][j]=v[j];else if(ty==8&&id==0&&j<3)out|=v[j];}}
        auto&v=constUsed[c->id];for(int k=0;k<224;k++)if(out[k]&&!own.count(k))v.push_back(k);std::sort(v.begin(),v.end());return v;
    }
    // Hand Remix "texture x vertex colour x tint" through the old texture-stage states, which shaders ignore.
    float texScale=1;
    void setScale(float f){
        if(f==texScale)return;texScale=f;D3DMATRIX m={};m.m[0][0]=m.m[1][1]=f;m.m[2][2]=m.m[3][3]=1;raw->SetTransform(D3DTS_TEXTURE0,&m);raw->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,f==1?D3DTTFF_DISABLE:D3DTTFF_COUNT2);
    }
    void usePaint(const Paint&p,bool vertexColour,bool fade=false){
        setScale(p.scale);
        int want=fade?2:vertexColour?1:0;
        if(stageMode!=want){
            raw->SetTextureStageState(0,D3DTSS_COLOROP,vertexColour?D3DTOP_MODULATE:D3DTOP_SELECTARG1);raw->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);raw->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
            raw->SetTextureStageState(0,D3DTSS_ALPHAOP,fade?D3DTOP_MODULATE:D3DTOP_SELECTARG1);raw->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);raw->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_DIFFUSE);
            raw->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_MODULATE);raw->SetTextureStageState(1,D3DTSS_COLORARG1,D3DTA_CURRENT);raw->SetTextureStageState(1,D3DTSS_COLORARG2,D3DTA_TFACTOR);
            raw->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);raw->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_CURRENT);raw->SetTextureStageState(2,D3DTSS_COLOROP,D3DTOP_DISABLE);stageMode=want;
        }
        auto b=[](float f){return (DWORD)(std::min(1.f,std::max(0.f,f))*255+.5f);};
        raw->SetRenderState(D3DRS_TEXTUREFACTOR,0xff000000|b(p.tint[0])<<16|b(p.tint[1])<<8|b(p.tint[2]));
    }
    bool instanceTint(UINT at,float f[4]){
        bool ok=false;{std::lock_guard<std::mutex> g(vbLock);auto i=vbCopies.find(st[2].b);if(i!=vbCopies.end()){if(at+16>i->second.data.size())return false;memcpy(f,i->second.data.data()+at,16);ok=true;}}
        if(!ok){void*p=nullptr;if(!st[2].b||FAILED(st[2].b->Lock(at,16,&p,D3DLOCK_READONLY))||!p)return false;memcpy(f,p,16);st[2].b->Unlock();}
        for(int i=0;i<4;i++)if(!std::isfinite(f[i]))return false;return true;
    }
    // Light fittings are drawn a second time as pure added light (texture x tint^2.2 x CONST_112). Remix treats an
    // additive surface as glowing, so that pass is handed over too.
    std::unordered_map<void*,int> glowPS;bool glows=true,glowDraw=false;unsigned glowCount=0;
    bool isGlow(const DrawKey&k){
        if(!glows||!haveCam||k.up||k.count<2||!rs[D3DRS_ALPHABLENDENABLE]||!(st[2].freq&D3DSTREAMSOURCE_INSTANCEDATA)||st[2].stride<64)return false;
        auto a=glowPS.find(ps);if(a==glowPS.end()){int g=-1;auto c=psCode.find(ps);
            if(c!=psCode.end()&&constReg(c->second.t,"CONST_110")<0&&constReg(c->second.t,"LIGHT_XFORM_ES")<0&&constReg(c->second.t,"INV_FRUSTUM")<0&&constReg(c->second.t,"s_t01",3)>=0)g=constReg(c->second.t,"CONST_112");
            a=glowPS.emplace(ps,g).first;}
        if(a->second<0||a->second>=224||colorSlot()<0)return false;
        auto it=shaders.find(vs);float v[4][4];bool ok=false;if(it!=shaders.end())for(int i=0;i<it->second.n&&!ok;i++)ok=readVP(it->second.base[i],v);
        if(!ok||fabsf(v[0][3])+fabsf(v[1][3])+fabsf(v[3][3])<.01f)return false;
        D3DMATRIX vw,pr;makeCamera(v,vw,pr);return fabsf(vw._41-view._41)+fabsf(vw._42-view._42)+fabsf(vw._43-view._43)<1.f&&fabsf(pr._11-proj._11)<.001f;
    }
    // Blood, signs, door numbers, emblems: one picture laid over a surface with ordinary see-through blending, "picture x vertex colour".
    std::unordered_map<void*,bool> decalPS;bool decals=true,decalDraw=false;unsigned decalCount=0;
    bool isDecal(const DrawKey&k){
        if(!decals||!haveCam||k.up||k.count<2||k.count>400||!rs[D3DRS_ALPHABLENDENABLE]||rs[D3DRS_ZWRITEENABLE]||rs[D3DRS_SRCBLEND]!=D3DBLEND_SRCALPHA||rs[D3DRS_DESTBLEND]!=D3DBLEND_INVSRCALPHA||!primary.id||target!=primary.id||!tex[0])return false;
        auto a=decalPS.find(ps);if(a==decalPS.end()){auto c=psCode.find(ps);unsigned reads=0,ops=0;if(c!=psCode.end()){auto&t=c->second.t;
                for(size_t i=1;i<t.size();){DWORD op=t[i];WORD q=(WORD)op;if(q==0xffff)break;if(q==0xfffe){i+=1+(op>>16&0x7fff);continue;}if(q==66)++reads;else if(q!=31&&q!=81)++ops;i+=1+(op>>24&15);}}
            a=decalPS.emplace(ps,reads==1&&ops==1).first;}
        if(!a->second||tex[0]->GetType()!=D3DRTYPE_TEXTURE)return false;
        auto it=shaders.find(vs);float v[4][4];bool ok=false;if(it!=shaders.end())for(int i=0;i<it->second.n&&!ok;i++)ok=readVP(it->second.base[i],v);
        if(!ok||fabsf(v[0][3])+fabsf(v[1][3])+fabsf(v[3][3])<.01f)return false;
        D3DMATRIX vw,pr;makeCamera(v,vw,pr);return fabsf(vw._41-view._41)+fabsf(vw._42-view._42)+fabsf(vw._43-view._43)<1.f&&fabsf(pr._11-proj._11)<.001f;
    }
    // The triangles of a mesh in its own units. Empty when the vertices are not the usual packed kind.
    struct Mesh{std::vector<float> v;float lo[3],hi[3];};
    std::map<std::tuple<void*,UINT,UINT,INT>,Mesh> meshes;
    const Mesh& mesh(INT base,UINT start,UINT prims){
        auto key=std::make_tuple((void*)vb,vbOffset,start,base);auto it=meshes.find(key);if(it!=meshes.end())return it->second;
        if(meshes.size()>4000)meshes.clear();
        Mesh&r=meshes[key];UINT n=prims*3;D3DINDEXBUFFER_DESC d={};void*q=nullptr,*v=nullptr;
        if(!ib||!vb||n>6000||vbStride<8||FAILED(ib->GetDesc(&d))||d.Format!=D3DFMT_INDEX16||FAILED(ib->Lock(start*2,n*2,&q,D3DLOCK_READONLY))||!q)return r;
        std::vector<unsigned short> ix((unsigned short*)q,(unsigned short*)q+n);ib->Unlock();unsigned lo=65535,hi=0;for(auto x:ix){lo=std::min(lo,(unsigned)x);hi=std::max(hi,(unsigned)x);}
        if(FAILED(vb->Lock(vbOffset+(base+(INT)lo)*vbStride,(hi-lo)*vbStride+8,&v,D3DLOCK_READONLY))||!v)return r;
        for(int k=0;k<3;k++)r.lo[k]=1e9f,r.hi[k]=-1e9f;bool ok=true;r.v.reserve(n*3);
        for(auto x:ix){short z[4];memcpy(z,(char*)v+(x-lo)*vbStride,8);if(z[3]!=1){ok=false;break;}for(int k=0;k<3;k++){float f=z[k]*.125f;r.v.push_back(f);r.lo[k]=std::min(r.lo[k],f);r.hi[k]=std::max(r.hi[k],f);}}
        vb->Unlock();if(!ok)r.v.clear();return r;
    }
    // Is one of the tiny, very strong bulbs inside this object? Then it is a lampshade, lit from within.
    bool smoothN=true,shades=true;float shadeGlow=1;unsigned shadeCount=0;
    const Lamp* bulbIn(const D3DMATRIX&m,UINT start,INT base){
        for(auto&l:lamps){if(l.spot||l.range>60||l.col[0]+l.col[1]+l.col[2]<20)continue;
            float d2=0;for(int k=0;k<3;k++)d2+=(m.m[3][k]-l.p[k])*(m.m[3][k]-l.p[k]);if(d2>150*150)continue;
            auto&g=mesh(base,start,curPrims);if(g.v.empty())return nullptr;bool in=true;float size=0;
            for(int a=0;a<3&&in;a++){float n2=0,t=0;for(int k=0;k<3;k++){n2+=m.m[a][k]*m.m[a][k];t+=(l.p[k]-m.m[3][k])*m.m[a][k];}if(n2<1e-6f)return nullptr;t/=n2;float pad=.05f*(g.hi[a]-g.lo[a]);in=t>=g.lo[a]-pad&&t<=g.hi[a]+pad;size=std::max(size,(g.hi[a]-g.lo[a])*sqrtf(n2));}
            if(in&&size<120)return &l;}
        return nullptr;
    }
    // Closed blinds do not stop the game's window beams: their stripes come from the picture the lamp projects. Cloth-like surfaces close
    // in front of such a lamp are therefore left out of shadows. Decided once per object, so it cannot flip while looking around.
    std::unordered_set<unsigned long long> veils;bool veilOn=true;unsigned veilCount=0;
    bool veil(const D3DMATRIX&m,UINT start,INT base,UINT prims){
        if(!veilOn||materialGroup()!=1)return false;
        unsigned long long k=1469598103934665603ull;k=mix(k,(unsigned)(size_t)vb);k=mix(k,start);k=mix(k,(unsigned)base);for(int i=0;i<3;i++)k=mix(k,(int)floorf(m.m[3][i]*4));
        if(veils.count(k))return true;
        for(auto&l:lamps){if(l.kind!=2)continue;auto&g=mesh(base,start,prims);if(g.v.empty())return false;
            float v[3],size=0;for(int c=0;c<3;c++){v[c]=m.m[3][c]-l.p[c];for(int a=0;a<3;a++)v[c]+=m.m[a][c]*(g.lo[a]+g.hi[a])*.5f;}
            for(int a=0;a<3;a++){float n2=0;for(int c=0;c<3;c++)n2+=m.m[a][c]*m.m[a][c];size=std::max(size,(g.hi[a]-g.lo[a])*sqrtf(n2));}
            float d=sqrtf(dot(v,v)),n=sqrtf(dot(l.d,l.d));if(size<100||d>.5f*l.range||dot(v,l.d)<.3f*d*n)continue;
            if(veils.size()>5000)veils.clear();veils.insert(k);if(logFile)fprintf(logFile,"blind ps=%u at %.0f %.0f %.0f size %.0f lets the beam through\n",psCode[ps].id,v[0]+l.p[0],v[1]+l.p[1],v[2]+l.p[2],size);return true;}
        return false;
    }
    // The game's lamps shine through everything. Some hang in the gap above a dropped ceiling, where Remix' shadows would
    // swallow them. Look straight up and down from each round lamp; if it is boxed in between two slabs, hang it below the lower one.
    struct Hang{float p[3],d[3],up,reach;bool spot;std::vector<float> down;unsigned since;float drop;};
    std::vector<Hang> hangs;std::unordered_set<unsigned long long> probed;unsigned probeLeft=0;UINT curPrims=0;bool lampDrop=true;
    Hang* hangOf(const Lamp&l){for(auto&h:hangs)if(h.spot==l.spot&&fabsf(h.p[0]-l.p[0])+fabsf(h.p[1]-l.p[1])+fabsf(h.p[2]-l.p[2])<6&&(!l.spot||dot(h.d,l.d)>.99f))return &h;return nullptr;}
    void hang(const Lamp&l){
        if(!lampDrop||!l.spot||l.range<100||hangOf(l))return;
        if(hangs.size()>256)hangs.clear();Hang h={};memcpy(h.p,l.p,12);const float dn[3]={0,-1,0};memcpy(h.d,l.spot?l.d:dn,12);float n=sqrtf(dot(h.d,h.d));if(!(n>.1f))return;for(float&x:h.d)x/=n;
        h.spot=l.spot;h.reach=l.spot?std::min(250.f,.47f*l.range):70;h.up=1e9f;h.since=frame;hangs.push_back(h);probed.clear();
    }
    // Where to put a lamp for Remix: past the slab, with the cone opened and the strength lowered so the pool of light stays the same.
    void place(Lamp&l){
        auto h=lampDrop?hangOf(l):nullptr;if(!h||h->drop<=0)return;const float D=h->drop;for(int i=0;i<3;i++)l.p[i]+=h->d[i]*D;
        if(l.spot){float R=std::max(.8f*l.range,D*1.5f),k=(R-D)/R;l.phi=std::min(2.9f,2*atanf(tanf(l.phi/2)/k));l.range*=k;}
        else{l.spot=true;l.phi=2.9f;memcpy(l.d,h->d,12);}
    }
    void probeLamps(D3DPRIMITIVETYPE t,INT base,UINT start,UINT prims,const D3DMATRIX&m){
        curPrims=prims;if(!probeLeft||hangs.empty()||t!=D3DPT_TRIANGLELIST||prims>2000)return;
        bool any=false;for(auto&h:hangs)any|=frame-h.since<600;if(!any)return;
        unsigned long long k=1469598103934665603ull;k=mix(k,(unsigned)(size_t)vb);k=mix(k,vbOffset);k=mix(k,start);k=mix(k,(unsigned)base);for(int i=0;i<3;i++)k=mix(k,(int)floorf(m.m[3][i]*4));
        if(!probed.insert(k).second)return;--probeLeft;auto&g=mesh(base,start,prims);if(g.v.empty())return;
        for(auto&h:hangs){if(frame-h.since>=600)continue;
            for(size_t i=0;i+9<=g.v.size();i+=9){float w[3][3];for(int a=0;a<3;a++){const float*q=&g.v[i+a*3];for(int c=0;c<3;c++)w[a][c]=q[0]*m.m[0][c]+q[1]*m.m[1][c]+q[2]*m.m[2][c]+m.m[3][c]-h.p[c];}
                float e1[3],e2[3],n[3],q[3],r[3];for(int c=0;c<3;c++)e1[c]=w[1][c]-w[0][c],e2[c]=w[2][c]-w[0][c];auto cross=[](const float*a,const float*b,float*o){o[0]=a[1]*b[2]-a[2]*b[1];o[1]=a[2]*b[0]-a[0]*b[2];o[2]=a[0]*b[1]-a[1]*b[0];};
                cross(e1,e2,n);float nl=sqrtf(dot(n,n));if(!(nl>1e-6f)||fabsf(n[1])<.7f*nl)continue; // floors and ceilings only: blinds and walls should cast shadows
                cross(h.d,e2,q);float det=dot(e1,q);if(fabsf(det)<1e-6f)continue;float o[3]={-w[0][0],-w[0][1],-w[0][2]},u=dot(o,q)/det;if(u<0||u>1)continue;
                cross(o,e1,r);float v=dot(h.d,r)/det;if(v<0||u+v>1)continue;float T=dot(e2,r)/det;if(T<=0)h.up=std::min(h.up,-T);else if(T<h.reach)h.down.push_back(T);}
            float low=0;for(float d:h.down)low=std::max(low,d);float was=h.drop;h.drop=(h.spot||h.up<30)&&low>0?low+10:0;
            if(h.drop!=was&&logFile)fprintf(logFile,"%s at %.0f %.0f %.0f is behind a slab (last one %.0f away): moved %.0f along its beam\n",h.spot?"spotlight":"lamp",h.p[0],h.p[1],h.p[2],low,h.drop);}
    }
    void additive(bool on){
        if(on){raw->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);raw->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);raw->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);raw->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);raw->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);}
        else for(auto x:{D3DRS_ALPHABLENDENABLE,D3DRS_BLENDOP,D3DRS_SRCBLEND,D3DRS_DESTBLEND,D3DRS_ZWRITEENABLE})raw->SetRenderState(x,rs[x]);
    }
    // Surfaces carry a material number in the alpha of the normal target; its group picks columns of a lighting table.
    // Group 2 glows by itself (window panes), group 1 lets light through (leaves, cloth).
    std::unordered_map<unsigned,std::pair<int,float>> matReg;float emitScale=1;unsigned emitCount=0;
    int materialGroup(){
        auto c=psCode.find(ps);if(c==psCode.end())return 0;auto it=matReg.find(c->second.id);
        if(it==matReg.end()){std::pair<int,float> r(-1,0.f);auto&t=c->second.t;auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};
            for(size_t i=1;i<t.size();){DWORD op=t[i];WORD q=(WORD)op;if(q==0xffff)break;if(q==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())break;
                if(q==1&&n==2&&type(t[i+1])==8&&(t[i+1]&0x7ff)==1&&(t[i+1]>>16&15)==8&&type(t[i+2])==2)r.first=(t[i+2]&0x7ff)*4+(t[i+2]>>22&3);
                i+=1+n;}
            if(r.first>=0)for(size_t i=1;i<t.size();){DWORD op=t[i];WORD q=(WORD)op;if(q==0xffff)break;if(q==0xfffe){i+=1+(op>>16&0x7fff);continue;}
                if(q==81&&(int)(t[i+1]&0x7ff)==r.first/4){memcpy(&r.second,&t[i+2+r.first%4],4);r.first=-2;break;}i+=1+(op>>24&15);}
            it=matReg.emplace(c->second.id,r).first;}
        float v=it->second.first==-2?it->second.second:it->second.first>=0&&it->second.first<224*4?pc[it->second.first/4][it->second.first%4]:0;
        return std::isfinite(v)&&v>=0&&v<=1?(int)floorf(256*v+.5f):0;
    }
    // Overlays are sent as plain triangles we work out ourselves: position / 8, picture position / 4096 and the colour to the power 2.2,
    // exactly what the game's vertex shader does. Its painted-on soft shadows (small white blurs) are left out: ray tracing makes real ones.
    bool readVB(IDirect3DVertexBuffer9*b,UINT off,UINT n,std::vector<unsigned char>&o){
        o.resize(n);{std::lock_guard<std::mutex> g(vbLock);auto i=vbCopies.find(b);if(i!=vbCopies.end()){if((size_t)off+n>i->second.data.size())return false;memcpy(o.data(),i->second.data.data()+off,n);return true;}}
        void*q=nullptr;if(FAILED(b->Lock(off,n,&q,D3DLOCK_READONLY))||!q)return false;memcpy(o.data(),q,n);b->Unlock();return true;
    }
    std::map<std::tuple<void*,UINT,UINT>,std::vector<unsigned short>> decalIx;unsigned decalSent=0,decalBad=0;
    bool softShadow(){auto&x=miniTex(tex[0]);D3DSURFACE_DESC q={};((IDirect3DTexture9*)tex[0])->GetLevelDesc(0,&q);if(!x.ok||q.Width>64||q.Height>64)return false;
        for(int i=0;i<MG;i++)for(int j=0;j<MG;j++)for(int k=0;k<3;k++)if(x.s.p[i][j][k]<.9f)return false;return true;}
    void drawDecal(D3DPRIMITIVETYPE t,INT base,UINT start,UINT prims,bool indexed=true){
        const bool strip=t==D3DPT_TRIANGLESTRIP;if((t!=D3DPT_TRIANGLELIST&&!strip)||!vb||(indexed&&!ib)||softShadow())return;
        IDirect3DVertexDeclaration9*d=nullptr;D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH+1];UINT m=MAXD3DDECLLENGTH+1;int pos=-1,uv=-1,col=-1;
        if(FAILED(raw->GetVertexDeclaration(&d))||!d)return;
        if(SUCCEEDED(d->GetDeclaration(e,&m)))for(UINT i=0;i<m&&e[i].Stream!=0xff;i++)if(e[i].Stream==0&&e[i].UsageIndex==0){
            if(e[i].Usage==D3DDECLUSAGE_POSITION&&e[i].Type==D3DDECLTYPE_FLOAT3)pos=e[i].Offset;if(e[i].Usage==D3DDECLUSAGE_TEXCOORD&&e[i].Type==D3DDECLTYPE_FLOAT2)uv=e[i].Offset;if(e[i].Usage==D3DDECLUSAGE_COLOR&&e[i].Type==D3DDECLTYPE_D3DCOLOR)col=e[i].Offset;}
        auto key=std::make_tuple(indexed?(void*)ib:nullptr,start*2+strip,prims);const UINT need=strip?prims+2:prims*3;auto it=decalIx.find(key);
        if(it==decalIx.end()&&pos>=0&&uv>=0&&col>=0){void*q=nullptr;D3DINDEXBUFFER_DESC g={};std::vector<unsigned short> x;
            if(!indexed){x.resize(need);for(UINT i=0;i<need;i++)x[i]=(unsigned short)i;}
            else if(SUCCEEDED(ib->GetDesc(&g))&&g.Format==D3DFMT_INDEX16&&SUCCEEDED(ib->Lock(start*2,need*2,&q,D3DLOCK_READONLY))&&q){x.assign((unsigned short*)q,(unsigned short*)q+need);ib->Unlock();}
            if(strip&&!x.empty()){std::vector<unsigned short> y;for(UINT i=0;i<prims;i++){auto a=x[i],b=x[i+1],c=x[i+2];if(a==b||b==c||a==c)continue;if(i&1)std::swap(a,b);y.push_back(a);y.push_back(b);y.push_back(c);}x.swap(y);}
            if(decalIx.size()>2000)decalIx.clear();it=decalIx.emplace(key,std::move(x)).first;}
        std::vector<unsigned char> raws;struct V{float x,y,z;DWORD c;float u,v;};std::vector<V> out;
        if(it!=decalIx.end()&&!it->second.empty()){auto&ix=it->second;unsigned lo=65535,hi=0;for(auto x:ix){lo=std::min(lo,(unsigned)x);hi=std::max(hi,(unsigned)x);}
            if(readVB(vb,vbOffset+(UINT)(base+(INT)lo)*vbStride,(hi-lo+1)*vbStride,raws)){out.reserve(ix.size());bool ok=true;
                for(auto x:ix){auto q=raws.data()+(x-lo)*vbStride;float a[3],w[2];DWORD k;memcpy(a,q+pos,12);memcpy(w,q+uv,8);memcpy(&k,q+col,4);
                    for(float f:a)ok&=std::isfinite(f);ok&=std::isfinite(w[0])&&std::isfinite(w[1]);
                    auto lin=[](DWORD v){return (DWORD)(powf((v&255)/255.f,2.2f)*255+.5f);};
                    out.push_back({a[0]*.125f,a[1]*.125f,a[2]*.125f,(k&0xff000000)|lin(k>>16)<<16|lin(k>>8)<<8|lin(k),w[0]/4096,w[1]/4096});}
                if(!ok)out.clear();}}
        if(out.empty())++decalBad;else{
            Paint p={0,{1,1,1},true,true,0};usePaint(p,true,true);D3DMATRIX id={};for(int j=0;j<4;j++)id.m[j][j]=1;raw->SetTransform(D3DTS_WORLD,&id);
            raw->SetVertexShader(nullptr);raw->SetPixelShader(nullptr);raw->SetTexture(0,tex[0]);raw->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE|D3DFVF_TEX1);
            raw->DrawPrimitiveUP(D3DPT_TRIANGLELIST,(UINT)out.size()/3,out.data(),sizeof(V));++decalSent;
            raw->SetVertexDeclaration(d);raw->SetVertexShader(vs);raw->SetPixelShader(ps);raw->SetStreamSource(0,vb,vbOffset,vbStride);}
        d->Release();
    }
    HRESULT drawWorld(D3DPRIMITIVETYPE t,INT base,UINT mn,UINT nv,UINT start,UINT prims){
        if(decalDraw){drawDecal(t,base,start,prims);return D3D_OK;}
        nowStart=start;nowPrims=prims;nowBase=base;
        const int slot=colorSlot();int bound=0;if(slot<0)++noColor;
        auto bind=[&](int k){if(k>=0&&k!=bound){raw->SetTexture(0,tex[k]);bound=k;}};
        const bool recolour=tints;if(recolour)raw->SetPixelShader(nullptr);else bind(slot);
        if(glowDraw){raw->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);raw->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);}
        auto pv=uvShader();if(pv)raw->SetVertexShader(pv);
        bool cutOn=false,shine=false;const bool emits=recolour&&!glowDraw&&!decalDraw&&emitScale>0&&materialGroup()==2;if(emits)++emitCount;
        auto colour=[&](const float*in){if(glowDraw){const float*g=pc[glowPS[ps]];Paint p={slot,{1,1,1},false,true,0};for(int i=0;i<3;i++)p.tint[i]=std::max(0.f,in[i])*powf(std::max(0.f,g[i]),1/2.2f);bind(slot);usePaint(p,false);}else if(recolour){auto&p=paint(slot,in);if(p.flat&&whiteTex){raw->SetTexture(0,whiteTex);bound=-1;}else if(p.own){raw->SetTexture(0,p.own);bound=-1;}else bind(p.slot);usePaint(p,p.vertexColour);
            if(emits&&!shine){shine=true;additive(true);}
            if(shine){Paint g=p;for(float&x:g.tint)x*=emitScale;usePaint(g,p.vertexColour);}
            // The shader throws away see-through pixels itself; without the shader the old alpha test has to do it.
            if(p.cut>=0&&!rs[D3DRS_ALPHATESTENABLE]){raw->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE);raw->SetRenderState(D3DRS_ALPHAREF,(DWORD)p.cut);raw->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_GREATEREQUAL);cutOn=true;}}};
        const float plain[4]={1,1,1,1};
        HRESULT hr=D3D_OK;
        const bool inst=(st[0].freq&D3DSTREAMSOURCE_INDEXEDDATA)&&(st[2].freq&D3DSTREAMSOURCE_INSTANCEDATA)&&st[2].stride>=48;
        if(inst){
            UINT n=st[0].freq&0x3fffffff;D3DMATRIX m;
            raw->SetStreamSourceFreq(0,D3DSTREAMSOURCE_INDEXEDDATA|1u);
            for(UINT i=0;i<n;i++){
                UINT at=st[2].off+i*st[2].stride;
                if(!instanceMatrix(at,m)){++noMatrix;continue;}
                float own[4]={1,1,1,1};if(recolour&&st[2].stride>=64&&!instanceTint(at+48,own))memcpy(own,plain,16);colour(own);
                raw->SetStreamSource(2,st[2].b,at,st[2].stride);raw->SetTransform(D3DTS_WORLD,&m);noteObject(base,start,prims,m);if(dump)dumpGeometry(t,base,start,prims,m);
                probeLamps(t,base,start,prims,m);
                const Lamp*bulb=recolour&&!glowDraw&&!decalDraw&&!shine&&shades&&prims<600?bulbIn(m,start,base):nullptr;
                // Lit shades are drawn as fully opaque "blended" surfaces: rtx.conf leaves those out of shadows, as the game does.
                const bool thin=!bulb&&recolour&&!glowDraw&&!decalDraw&&!shine&&veil(m,start,base,prims);
                if(bulb||thin){raw->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);raw->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);raw->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);raw->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);}
                hr=raw->DrawIndexedPrimitive(t,base,mn,nv,start,prims);++copies;if(thin)additive(false);
                // A shade with its bulb on: a second, glowing layer. Remix merges draws at the same place, so it is a touch larger.
                if(bulb){
                    Paint p=shadeGlowPaint(paint(slot,own),*bulb);bind(p.slot);
                    auto&g=mesh(base,start,prims);D3DMATRIX big=m;const float grow=1.012f;
                    for(int c=0;c<3;c++){float mid=m.m[3][c];for(int a=0;a<3;a++)mid+=m.m[a][c]*(g.lo[a]+g.hi[a])*.5f;for(int a=0;a<3;a++)big.m[a][c]*=grow;big.m[3][c]=mid+(m.m[3][c]-mid)*grow;}
                    usePaint(p,p.vertexColour);additive(true);raw->SetTransform(D3DTS_WORLD,&big);raw->DrawIndexedPrimitive(t,base,mn,nv,start,prims);additive(false);++shadeCount;}
            }
            raw->SetStreamSource(2,st[2].b,st[2].off,st[2].stride);raw->SetStreamSourceFreq(0,st[0].freq);
            m={};for(int j=0;j<4;j++)m.m[j][j]=1;raw->SetTransform(D3DTS_WORLD,&m);
        }else{colour(plain);D3DMATRIX id={};noteObject(base,start,prims,id);hr=raw->DrawIndexedPrimitive(t,base,mn,nv,start,prims);}
        if(shine)additive(false);
        setScale(1);
        if(cutOn){raw->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);raw->SetRenderState(D3DRS_ALPHAREF,rs[D3DRS_ALPHAREF]);raw->SetRenderState(D3DRS_ALPHAFUNC,rs[D3DRS_ALPHAFUNC]);}
        if(bound)raw->SetTexture(0,tex[0]);if(pv)raw->SetVertexShader(vs);if(recolour)raw->SetPixelShader(ps);
        if(glowDraw){raw->SetRenderState(D3DRS_SRCBLEND,rs[D3DRS_SRCBLEND]);raw->SetRenderState(D3DRS_DESTBLEND,rs[D3DRS_DESTBLEND]);}
        return hr;
    }
    bool before(const DrawKey&k){
        ++draws;if(target==back)++backDraws;
        bool world=isWorld(k);glowDraw=!world&&mode==FILTERED&&!hudDone&&isGlow(k);if(glowDraw){world=true;++glowCount;}decalDraw=!world&&mode==FILTERED&&!hudDone&&isDecal(k);if(decalDraw){world=true;++decalCount;}
        if(dump){dumpDraw(k,world);if(world||(rs[D3DRS_ALPHABLENDENABLE]&&k.count<200&&target==primary.id)||(psCode.count(ps)&&constReg(psCode[ps].t,"LIGHT_XFORM_ES")>=0))dumpMaterial(k);}
        if(mode==ORIGINAL){hide();return false;}
        if(world){
            show();
            if(!haveCam||!applied){
                D3DMATRIX id={};for(int j=0;j<4;j++)id.m[j][j]=1;
                raw->SetTransform(D3DTS_WORLD,&id);raw->SetTransform(D3DTS_VIEW,&view);raw->SetTransform(D3DTS_PROJECTION,&proj);applied=true;
            }
            haveCam=true;++sent;if(mode==FILTERED)feedLamps();return mode==FILTERED;
        }
        readLamp();readFlash();
        if(mode==LEGACY){show();restore();return false;}
        if(hud&&!hudDone&&sent&&isHud())injectNow();
        hide();return false;
    }
#include "IDirect3DDevice9.inc"
};
struct Factory final:IDirect3D9{
    IDirect3D9* raw;
    Factory(IDirect3D9* d):raw(d){}
#include "IDirect3D9.inc"
};
extern "C" IDirect3D9* WINAPI Make9(UINT version){
    openLog();
    char path[MAX_PATH]={}; GetModuleFileNameA(nullptr,path,MAX_PATH);
    auto slash=strrchr(path,'\\');if(!slash)return nullptr;
    slash[1]=0;strcat_s(path,"di_remix.dll");
    static auto mod=LoadLibraryA(path);
    auto make=(decltype(&Direct3DCreate9))GetProcAddress(mod,"Direct3DCreate9");
    auto d=make?make(version):nullptr;
    if(logFile){fprintf(logFile,"Create9 %p\n",d);fflush(logFile);}
    return d?new Factory(d):nullptr;
}
#include "forward.inc"
