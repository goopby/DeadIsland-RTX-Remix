// What colour does the game really give a surface? Remix only sees one texture, but the game multiplies it by
// tints, masks and further textures. This runs the game's own pixel shader over small copies of its textures,
// then finds the single texture and tint that come closest.
enum{MG=16};
struct Small{float p[MG][MG][4],mean[4],contrast;};
// Every pixel of one level of a texture, whatever its format.
template<class F>static bool texels(IDirect3DTexture9*x,DWORD l,const D3DSURFACE_DESC&q,F put){
    const bool d1=q.Format==D3DFMT_DXT1,d3=q.Format==D3DFMT_DXT3,d5=q.Format==D3DFMT_DXT5,a8=q.Format==D3DFMT_A8R8G8B8,x8=q.Format==D3DFMT_X8R8G8B8,l8=q.Format==D3DFMT_L8;
    if(!(d1||d3||d5||a8||x8||l8)||q.Width>4096||q.Height>4096)return false;
    D3DLOCKED_RECT r={};if(FAILED(x->LockRect(l,&r,nullptr,D3DLOCK_READONLY))||!r.pBits)return false;
    const auto bits=(const unsigned char*)r.pBits;
    if(d1||d3||d5)for(UINT by=0;by<(q.Height+3)/4;by++)for(UINT bx=0;bx<(q.Width+3)/4;bx++){
        auto b=bits+by*r.Pitch+bx*(d1?8:16),c=d1?b:b+8;unsigned c0=c[0]|c[1]<<8,c1=c[2]|c[3]<<8;float p[4][4];
        auto un=[](unsigned v,float*f){f[0]=(v>>11)/31.f;f[1]=(v>>5&63)/63.f;f[2]=(v&31)/31.f;f[3]=1;};un(c0,p[0]);un(c1,p[1]);
        bool four=!d1||c0>c1;for(int k=0;k<4;k++){p[2][k]=four?(2*p[0][k]+p[1][k])/3:(p[0][k]+p[1][k])/2;p[3][k]=four?(p[0][k]+2*p[1][k])/3:0;}
        float a[8]={b[0]/255.f,b[1]/255.f};unsigned long long ab=0;
        if(d5){for(int k=2;k<8;k++)a[k]=b[0]>b[1]?((8-k)*a[0]+(k-1)*a[1])/7:k<6?((6-k)*a[0]+(k-1)*a[1])/5:k==6?0.f:1.f;for(int k=0;k<6;k++)ab|=(unsigned long long)b[2+k]<<(8*k);}
        for(int i=0;i<16;i++){auto f=p[c[4+i/4]>>(2*(i%4))&3];float A=d5?a[ab>>(3*i)&7]:d3?(b[i/2]>>(4*(i&1))&15)/15.f:f[3];put(bx*4+i%4,by*4+i/4,f[0],f[1],f[2],A);}
    }else for(UINT y=0;y<q.Height;y++)for(UINT i=0;i<q.Width;i++){
        auto b=bits+y*r.Pitch+i*(l8?1:4);if(l8)put(i,y,b[0]/255.f,b[0]/255.f,b[0]/255.f,1);else put(i,y,b[2]/255.f,b[1]/255.f,b[0]/255.f,a8?b[3]/255.f:1);}
    x->UnlockRect(l);return true;
}
struct Picture{UINT w=0,h=0;std::vector<float> p;};
static bool picture(IDirect3DTexture9*x,UINT most,Picture&o){
    D3DSURFACE_DESC q={};DWORD n=x->GetLevelCount(),l=0;if(FAILED(x->GetLevelDesc(0,&q))||(q.Usage&D3DUSAGE_RENDERTARGET)||q.Pool==D3DPOOL_DEFAULT)return false;
    while(l+1<n&&std::max(q.Width>>l,q.Height>>l)>most)l++;x->GetLevelDesc(l,&q);o.w=q.Width;o.h=q.Height;if(!o.w||!o.h||o.w>1024||o.h>1024)return false;o.p.assign(o.w*o.h*4,0);
    return texels(x,l,q,[&](UINT i,UINT j,float R,float G,float B,float A){if(i<o.w&&j<o.h){auto t=&o.p[(j*o.w+i)*4];t[0]=R;t[1]=G;t[2]=B;t[3]=A;}});
}
static bool shrink(IDirect3DTexture9*x,Small&o){
    D3DSURFACE_DESC q={};DWORD n=x->GetLevelCount(),l=0;if(FAILED(x->GetLevelDesc(0,&q)))return false;
    while(l+1<n&&(q.Width>>(l+1))>=32&&(q.Height>>(l+1))>=32)l++;
    x->GetLevelDesc(l,&q);if((q.Usage&D3DUSAGE_RENDERTARGET)||q.Pool==D3DPOOL_DEFAULT)return false;
    std::vector<float> sum(MG*MG*5);double lum=0,lum2=0,lumN=0;
    auto put=[&](UINT px,UINT py,float R,float G,float B,float A){if(px>=q.Width||py>=q.Height)return;double w=(R+G+B)/3;lum+=w;lum2+=w*w;lumN+=1;auto s=&sum[((py*MG/q.Height)*MG+px*MG/q.Width)*5];s[0]+=R;s[1]+=G;s[2]+=B;s[3]+=A;s[4]+=1;};
    if(!texels(x,l,q,put))return false;
    float all[5]={};for(int i=0;i<MG*MG;i++)for(int k=0;k<5;k++)all[k]+=sum[i*5+k];if(all[4]<1)return false;
    for(int k=0;k<4;k++)o.mean[k]=all[k]/all[4];lum/=lumN;o.contrast=(float)(sqrt(std::max(0.,lum2/lumN-lum*lum))/std::max(lum,.02));
    for(int y=0;y<MG;y++)for(int i=0;i<MG;i++){auto s=&sum[(y*MG+i)*5];for(int k=0;k<4;k++)o.p[y][i][k]=s[4]>0?s[k]/s[4]:o.mean[k];}
    return true;
}
struct ShaderIn{const std::vector<DWORD>*code;const Small*tex[16];const float(*pc)[4];float vary[16][4];int uv;}; // vary: value of each TEXCOORD
// Surface colour (oC0) at every sample. False when the shader does something this cannot follow.
static bool shadeKill=false; // set when the first sample was thrown away by texkill
static bool shade(const ShaderIn&in,float (*out)[3],bool first=false){
    shadeKill=false;
    auto&t=*in.code;if(t.empty()||(t[0]>>16)!=0xffff)return false;
    auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};
    static thread_local float cst[256][4];memset(cst,0,sizeof cst);memcpy(cst,in.pc,224*16);int vuse[16];for(int&v:vuse)v=-1;
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())return false;
        if(c==81&&(t[i+1]&0x7ff)<256)memcpy(cst[t[i+1]&0x7ff],&t[i+2],16);
        if(c==31&&type(t[i+2])==1&&(t[i+2]&0x7ff)<16)vuse[t[i+2]&0x7ff]=(t[i+1]&31)==5?(int)(t[i+1]>>16&15):16;
        i+=1+n;}
    for(int gy=0;gy<MG;gy++)for(int gx=0;gx<MG;gx++){
        float r[32][4]={},o0[4]={};bool wrote=false;
        for(size_t i=1;i<t.size();){
            DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}
            size_t n=op>>24&15,a=i+1;i+=1+n;if(c==65&&gx+gy==0&&type(t[a])==0&&(t[a]&0x7ff)<32){auto z=r[t[a]&0x7ff];for(int q=0;q<3;q++)if(z[q]<0)shadeKill=true;}if(c==31||c==81||c==0||c==65||c==47||c==48)continue;if(n<2||n>5)return false;
            float s[4][4]={};bool second=false;
            for(size_t k=1;k<n;k++){DWORD p=t[a+k];if(p&0x2000)return false;int ty=type(p),id=p&0x7ff;if(ty==10)continue;float v[4]={};
                if(ty==0&&id<32)memcpy(v,r[id],16);else if(ty==2&&id<256)memcpy(v,cst[id],16);
                else if(ty==1&&id<16){int u=vuse[id];if(u==in.uv){v[0]=(gx+.5f)/MG;v[1]=(gy+.5f)/MG;v[2]=v[3]=.5f;if(k==1&&(p>>16&3)>1)second=true;}else if(u>=0&&u<16)memcpy(v,in.vary[u],16);else v[2]=1;}
                else if(ty==17&&id==1)v[0]=v[1]=v[2]=v[3]=1; // vFace: seen from the front
                else return false;
                int m=p>>24&15;for(int q=0;q<4;q++){float f=v[p>>(16+2*q)&3];if(m==11||m==12)f=fabsf(f);if(m==1||m==12)f=-f;s[k-1][q]=f;}
                if(m&&m!=1&&m!=11&&m!=12)return false;}
            float d[4]={};auto dp=[&](int m){float x=0;for(int q=0;q<m;q++)x+=s[0][q]*s[1][q];return x;};auto all=[&](float x){for(float&q:d)q=x;};
            #define EACH(e) for(int q=0;q<4;q++)d[q]=e
            switch(c){
            case 1:EACH(s[0][q]);break;case 2:EACH(s[0][q]+s[1][q]);break;case 3:EACH(s[0][q]-s[1][q]);break;case 4:EACH(s[0][q]*s[1][q]+s[2][q]);break;case 5:EACH(s[0][q]*s[1][q]);break;
            case 6:all(s[0][0]?1/s[0][0]:0);break;case 7:all(s[0][0]?1/sqrtf(fabsf(s[0][0])):0);break;case 8:all(dp(3));break;case 9:all(dp(4));break;
            case 10:EACH(std::min(s[0][q],s[1][q]));break;case 11:EACH(std::max(s[0][q],s[1][q]));break;case 12:EACH(s[0][q]<s[1][q]?1.f:0.f);break;case 13:EACH(s[0][q]>=s[1][q]?1.f:0.f);break;
            case 14:all(powf(2,s[0][0]));break;case 15:all(s[0][0]?log2f(fabsf(s[0][0])):-30);break;case 18:EACH(s[0][q]*(s[1][q]-s[2][q])+s[2][q]);break;case 19:EACH(s[0][q]-floorf(s[0][q]));break;
            case 32:all(powf(fabsf(s[0][0]),s[1][0]));break;case 33:for(int q=0;q<3;q++)d[q]=s[0][(q+1)%3]*s[1][(q+2)%3]-s[0][(q+2)%3]*s[1][(q+1)%3];break;case 35:EACH(fabsf(s[0][q]));break;
            case 36:{float l=s[0][0]*s[0][0]+s[0][1]*s[0][1]+s[0][2]*s[0][2];l=l>0?1/sqrtf(l):0;EACH(s[0][q]*l);break;}
            case 88:EACH(s[0][q]>=0?s[1][q]:s[2][q]);break;case 90:all(dp(2)+s[2][0]);break;
            case 66:case 93:case 95:{unsigned k=t[a+2]&15;auto x=in.tex[k];if(x){if(second||!std::isfinite(s[0][0])||!std::isfinite(s[0][1])||fabsf(s[0][0])>1e6f||fabsf(s[0][1])>1e6f)memcpy(d,x->mean,16);
                else memcpy(d,x->p[(int)((s[0][1]-floorf(s[0][1]))*MG)&(MG-1)][(int)((s[0][0]-floorf(s[0][0]))*MG)&(MG-1)],16);}break;}
            default:return false;}
            #undef EACH
            DWORD p=t[a];bool sat=p>>20&1;int ty=type(p),id=p&0x7ff;float*to=ty==0&&id<32?r[id]:ty==8&&id==0?o0:nullptr;if(ty==8&&id==0)wrote=true;
            if(to)for(int q=0;q<4;q++)if(p>>(16+q)&1){float f=std::isfinite(d[q])?d[q]:0;to[q]=sat?std::min(1.f,std::max(0.f,f)):f;}
        }
        if(first)return true;
        if(!wrote)return false;for(int q=0;q<3;q++)out[gy*MG+gx][q]=std::min(1.f,std::max(0.f,o0[q]));
    }
    return true;
}
// Samplers read straight at the main texture coordinate, not scaled or from the second set.
static unsigned directSamplers(const std::vector<DWORD>&t,int uv){
    unsigned m=0;auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};int reg=-1;
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())break;
        if(c==31&&type(t[i+2])==1&&(t[i+1]&31)==5&&(int)(t[i+1]>>16&15)==uv)reg=t[i+2]&0x7ff;
        if(c==66&&n>=3&&type(t[i+2])==1&&(int)(t[i+2]&0x7ff)==reg&&(t[i+2]>>16&15)==4)m|=1u<<(t[i+3]&15);
        i+=1+n;}
    return m;
}
// Textures the shader repeats: "mul r.xy, constant, uv" and then a read at r. scale[sampler] = the constant, 0 for all others.
static void repeatedSamplers(const std::vector<DWORD>&t,int uv,const float (*pc)[4],float scale[16]){
    memset(scale,0,64);auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};int reg=-1;float now[32]={};
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())break;
        if(c==31&&type(t[i+2])==1&&(t[i+1]&31)==5&&(int)(t[i+1]>>16&15)==uv)reg=t[i+2]&0x7ff;
        if(c==66&&n>=3&&type(t[i+2])==0&&(t[i+2]&0x7ff)<32&&(t[i+2]>>16&15)==4&&now[t[i+2]&31]>0)scale[t[i+3]&15]=now[t[i+2]&31];
        if(c!=31&&c!=81&&n>=1&&type(t[i+1])==0&&(t[i+1]&0x7ff)<32){float v=0;
            if(c==5&&n==3&&(t[i+1]>>16&15)==3)for(int k=2;k<=3;k++){DWORD a=t[i+k],b=t[i+5-k];int w=a>>16&3;
                if(type(a)==2&&(a&0x7ff)<224&&(a>>18&3)==(DWORD)w&&!(a>>24&15)&&type(b)==1&&(int)(b&0x7ff)==reg&&(b>>16&15)==4&&!(b>>24&15))v=pc[a&0x7ff][w];}
            now[t[i+1]&31]=std::isfinite(v)&&v>.05f&&v<65?v:0;}
        i+=1+n;}
}
// Which TEXCOORD outputs of a vertex shader are plain copies of the vertex colour (1) or the copy's own tint (2)? 3: only w, from the vertex colour's alpha.
static void colourOutputs(const std::vector<DWORD>&t,char kind[16]){
    memset(kind,0,16);auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};char in[16]={};int out[16];for(int&o:out)o=-1;
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())break;
        if(c==31){int us=t[i+1]&31,ix=t[i+1]>>16&15,ty=type(t[i+2]),rg=t[i+2]&0x7ff;if(rg<16){if(ty==1)in[rg]=us==10&&ix==0?1:us==5&&ix==7?2:0;if(ty==6&&us==5)out[rg]=ix;}}
        else if(c==1&&n==2&&type(t[i+1])==6&&type(t[i+2])==1){int o=t[i+1]&0x7ff,v=t[i+2]&0x7ff;if(o<16&&v<16&&out[o]>=0&&(t[i+1]>>16&7)==7)kind[out[o]]=in[v];
            else if(o<16&&v<16&&out[o]>=0&&(t[i+1]>>16&15)==8&&(t[i+2]>>22&3)==3&&in[v]==1&&!kind[out[o]])kind[out[o]]=3;}
        i+=1+n;}
}

// Values a vertex shader sends out that do not depend on the vertex: only on constants and the copy's own TEXCOORD7. NaN = unknown.
static void vsKnown(const std::vector<DWORD>&t,const float(*pc)[4],const float inst[4],float o[16][4]){
    const float no=NAN;for(int i=0;i<16;i++)for(int k=0;k<4;k++)o[i][k]=no;
    auto type=[](DWORD p){return (int)((p>>28&7)|(p>>8&0x18));};static thread_local float cst[256][4],r[32][4];memcpy(cst,pc,sizeof cst);for(auto&x:r)for(float&y:x)y=no;
    int own=-1,out[16];for(int&x:out)x=-1;
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}size_t n=op>>24&15;if(i+n>=t.size())return;const DWORD*a=&t[i+1];i+=1+n;
        if(c==81){if((a[0]&0x7ff)<256)memcpy(cst[a[0]&0x7ff],a+1,16);continue;}
        if(c==31){int us=a[0]&31,ix=a[0]>>16&15,ty=type(a[1]),rg=a[1]&0x7ff;if(ty==1&&us==5&&ix==7)own=rg;if(ty==6&&us==5&&rg<16)out[rg]=ix;continue;}
        if(n<2||n>4)continue;
        float s[3][4],d[4]={no,no,no,no};bool rel=false;
        for(size_t k=1;k<n;k++){DWORD p=a[k];int ty=type(p),id=p&0x7ff,m=p>>24&15;if(p&0x2000)rel=true;float v[4]={no,no,no,no};
            if(ty==0&&id<32)memcpy(v,r[id],16);else if(ty==2&&id<256)memcpy(v,cst[id],16);else if(ty==1&&id==own)memcpy(v,inst,16);
            for(int q=0;q<4;q++){float f=v[p>>(16+2*q)&3];s[k-1][q]=m==0?f:m==1?-f:m==11?fabsf(f):m==12?-fabsf(f):no;}}
        if(rel)break; // more words follow than this reads: stop, the rest stays unknown
        for(int q=0;q<4;q++)switch(c){
            case 1:d[q]=s[0][q];break;case 2:d[q]=s[0][q]+s[1][q];break;case 3:d[q]=s[0][q]-s[1][q];break;case 4:if(n==4)d[q]=s[0][q]*s[1][q]+s[2][q];break;case 5:d[q]=s[0][q]*s[1][q];break;
            case 8:d[q]=s[0][0]*s[1][0]+s[0][1]*s[1][1]+s[0][2]*s[1][2];break;case 9:d[q]=s[0][0]*s[1][0]+s[0][1]*s[1][1]+s[0][2]*s[1][2]+s[0][3]*s[1][3];break;case 19:d[q]=s[0][q]-floorf(s[0][q]);break;default:break;}
        int ty=type(a[0]),id=a[0]&0x7ff;float*to=ty==0&&id<32?r[id]:ty==6&&id<16&&out[id]>=0?o[out[id]]:nullptr;
        if(to)for(int q=0;q<4;q++)if(a[0]>>(16+q)&1)to[q]=(a[0]>>20&1)?std::min(1.f,std::max(0.f,d[q])):d[q];}
}

// The alpha (0-255) below which a shader throws pixels away, or -1 if it does not do so by texture alpha.
static int killRef(const std::vector<DWORD>&t,int uv,const float(*pc)[4]){
    static std::unordered_map<unsigned long long,int> known;bool kill=false;unsigned long long h=1469598103934665603ull;
    for(size_t i=1;i<t.size();){DWORD op=t[i];WORD c=(WORD)op;if(c==0xffff)break;if(c==0xfffe){i+=1+(op>>16&0x7fff);continue;}kill|=c==65;i+=1+(op>>24&15);}
    if(!kill)return -1;for(DWORD x:t)h=(h^x)*1099511628211ull;auto k=known.find(h);if(k!=known.end())return k->second;
    static Small s;static float out[MG*MG][3];ShaderIn in={};in.code=&t;in.pc=pc;in.uv=uv;for(auto&x:in.tex)x=&s;for(auto&v:in.vary)v[2]=v[3]=1;
    auto dead=[&](int a){for(auto&y:s.p)for(auto&x:y){x[0]=x[1]=x[2]=.5f;x[3]=a/255.f;}s.mean[0]=s.mean[1]=s.mean[2]=.5f;s.mean[3]=a/255.f;return shade(in,out,true)&&shadeKill;};
    int r=-1;if(dead(0))for(int a=1;a<256;a++)if(!dead(a)){r=a;break;}
    return known[h]=r;
}
