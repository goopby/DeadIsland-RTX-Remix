// Small 32-bit D3D9 scene: 40 solid world draws, 10 blended, 5 HUD quads per frame, plus Reset and leak checks.
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#pragma comment(lib,"user32") 
#pragma comment(lib,"d3dcompiler")
#pragma comment(lib,"gdi32")
#define _CRT_SECURE_NO_WARNINGS
#pragma warning(disable:4996)
#define CK(x) do{HRESULT h_=(x);if(FAILED(h_)){printf("FAIL %s %08lx\n",#x,h_);return 1;}}while(0)
int main(int ac,char**av){
  setvbuf(stdout,nullptr,_IONBF,0);
  int frames=ac>1?atoi(av[1]):120; bool reset=ac>2&&atoi(av[2]);
  const int W=1280,H=720;
  WNDCLASSA wc={};wc.lpfnWndProc=DefWindowProcA;wc.lpszClassName="t";RegisterClassA(&wc);
  HWND w=CreateWindowExA(WS_EX_TOPMOST,"t","filter test",WS_POPUP|WS_VISIBLE,0,0,W,H,0,0,0,0);
  auto mod=LoadLibraryA("d3d9.dll");auto mk=(decltype(&Direct3DCreate9))GetProcAddress(mod,"Direct3DCreate9");
  auto d3=mk(D3D_SDK_VERSION);if(!d3){puts("no d3d");return 1;}
  D3DPRESENT_PARAMETERS pp={};pp.Windowed=1;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;pp.BackBufferWidth=W;pp.BackBufferHeight=H;pp.BackBufferFormat=D3DFMT_X8R8G8B8;pp.hDeviceWindow=w;pp.EnableAutoDepthStencil=1;pp.AutoDepthStencilFormat=D3DFMT_D24S8;
  IDirect3DDevice9*d=nullptr;CK(d3->CreateDevice(0,D3DDEVTYPE_HAL,w,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&d));
  const char*vsrc="float4x4 vp:register(c0);float4 off:register(c10);struct O{float4 p:POSITION;float2 t:TEXCOORD0;};O main(float4 p:POSITION,float2 t:TEXCOORD0){O o;o.p=float4(dot(float4(p.xyz+off.xyz,1),vp[0]),dot(float4(p.xyz+off.xyz,1),vp[1]),dot(float4(p.xyz+off.xyz,1),vp[2]),dot(float4(p.xyz+off.xyz,1),vp[3]));o.t=t;return o;}";
  const char*psrc="sampler s;float4 main(float2 t:TEXCOORD0):COLOR{return tex2D(s,t);}";
  ID3DBlob*b=nullptr,*e=nullptr;
  if(FAILED(D3DCompile(vsrc,strlen(vsrc),0,0,0,"main","vs_3_0",D3DCOMPILE_PACK_MATRIX_ROW_MAJOR,0,&b,&e))){puts((char*)e->GetBufferPointer());return 1;}
  IDirect3DVertexShader9*vs;CK(d->CreateVertexShader((DWORD*)b->GetBufferPointer(),&vs));b->Release();
  if(FAILED(D3DCompile(psrc,strlen(psrc),0,0,0,"main","ps_3_0",0,0,&b,&e))){puts((char*)e->GetBufferPointer());return 1;}
  IDirect3DPixelShader9*ps;CK(d->CreatePixelShader((DWORD*)b->GetBufferPointer(),&ps));b->Release();
  struct V{float x,y,z,u,v;};V cube[8];for(int i=0;i<8;i++)cube[i]={i&1?40.f:-40.f,i&2?40.f:-40.f,i&4?40.f:-40.f,(float)(i&1),(float)((i>>1)&1)};
  WORD id[36]={0,2,1,1,2,3,4,5,6,5,7,6,0,1,4,1,5,4,2,6,3,3,6,7,0,4,2,2,4,6,1,3,5,3,7,5};void*m;
  IDirect3DVertexBuffer9*vb;CK(d->CreateVertexBuffer(sizeof cube,0,0,D3DPOOL_MANAGED,&vb,0));vb->Lock(0,0,&m,0);memcpy(m,cube,sizeof cube);vb->Unlock();
  IDirect3DIndexBuffer9*ib;CK(d->CreateIndexBuffer(sizeof id,0,D3DFMT_INDEX16,D3DPOOL_MANAGED,&ib,0));ib->Lock(0,0,&m,0);memcpy(m,id,sizeof id);ib->Unlock();
  IDirect3DTexture9*tx;CK(d->CreateTexture(64,64,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&tx,0));D3DLOCKED_RECT lr;tx->LockRect(0,&lr,0,0);for(int y=0;y<64;y++)for(int x=0;x<64;x++)((DWORD*)((char*)lr.pBits+y*lr.Pitch))[x]=((x^y)&8)?0xffc0a080:0xff406080;tx->UnlockRect(0);
  for(int f=0;f<frames;f++){
    MSG g;while(PeekMessageA(&g,0,0,0,1))DispatchMessageA(&g);
    if(reset&&f==frames/2){CK(d->Reset(&pp));puts("reset ok");}
    CK(d->BeginScene());d->Clear(0,0,3,0xff203040,1,0);
    d->SetVertexShader(vs);d->SetPixelShader(ps);d->SetTexture(0,tx);d->SetFVF(D3DFVF_XYZ|D3DFVF_TEX1);d->SetStreamSource(0,vb,0,20);d->SetIndices(ib);d->SetRenderState(D3DRS_CULLMODE,1);
    float x=.926971f,y=x*W/H,z=1.00001f,cx=1000,cy=200,cz=-500;
    float vp[16]={x,0,0,-cx*x, 0,y,0,-cy*y, 0,0,z,-cz*z-10, 0,0,1,-cz};
    d->SetVertexShaderConstantF(0,vp,4);
    for(int i=0;i<50;i++){
      float o[4]={cx+(i%10-4.5f)*100,cy+(i/10-2)*100.f,300,0};d->SetVertexShaderConstantF(10,o,1);
      d->SetRenderState(D3DRS_ALPHABLENDENABLE,i>=40);d->SetRenderState(D3DRS_SRCBLEND,5);d->SetRenderState(D3DRS_DESTBLEND,6);
      CK(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,8,0,12));
    }
    d->SetRenderState(D3DRS_ALPHABLENDENABLE,0);d->SetRenderState(D3DRS_ZENABLE,0);
    float ui[16]={1,0,0,0,0,1,0,0,0,0,1,0,2.f/W,-2.f/H,-1.0004f,1.0007f};d->SetVertexShaderConstantF(0,ui,4);
    for(int i=0;i<5;i++){V q[4]={{-.9f+i*.1f,.7f,0.f,0,0},{-.82f+i*.1f,.7f,0.f,1,0},{-.9f+i*.1f,.6f,0.f,0,1},{-.82f+i*.1f,.6f,0.f,1,1}};float o[4]={};d->SetVertexShaderConstantF(10,o,1);CK(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,q,20));}
    d->SetRenderState(D3DRS_ZENABLE,1);
    CK(d->EndScene());
    if(f==frames-1){IDirect3DSurface9*bb;CK(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&bb));bb->Release();}
    CK(d->Present(0,0,0,0));
    if(ac>3&&f==frames-2){ // save what is really on screen in our own window
      Sleep(200);HDC s=GetDC(0),c=CreateCompatibleDC(s);HBITMAP h=CreateCompatibleBitmap(s,W,H);SelectObject(c,h);BitBlt(c,0,0,W,H,s,0,0,SRCCOPY);
      BITMAPINFOHEADER bi={40,W,-H,1,32};static DWORD px[W*H];GetDIBits(c,h,0,H,px,(BITMAPINFO*)&bi,0);
      BITMAPFILEHEADER fh={0x4d42,54+sizeof px,0,0,54};FILE*o=fopen(av[3],"wb");fwrite(&fh,14,1,o);fwrite(&bi,40,1,o);fwrite(px,sizeof px,1,o);fclose(o);
    }
  }
  d->SetTexture(0,0);d->SetVertexShader(0);d->SetPixelShader(0);d->SetIndices(0);d->SetStreamSource(0,0,0,0);
  tx->Release();vb->Release();ib->Release();vs->Release();ps->Release();
  printf("device refs left %lu\n",d->Release());printf("d3d refs left %lu\n",d3->Release());puts("DONE");return 0;
}
