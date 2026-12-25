#include <windows.h>
#include <d3d9.h>
extern "C" IDirect3D9* WINAPI Fwd(UINT v){char p[MAX_PATH];GetSystemDirectoryA(p,MAX_PATH);strcat_s(p,"\\d3d9.dll");auto m=LoadLibraryA(p);auto f=(decltype(&Direct3DCreate9))GetProcAddress(m,"Direct3DCreate9");return f?f(v):nullptr;}
