"""Generate typed COM forwarding methods from the installed Windows SDK."""
import os,re,pathlib
h=(pathlib.Path(os.environ['WindowsSdkDir'])/'Include'/os.environ['WindowsSDKVersion'].strip('\\')/'shared/d3d9.h').read_text()
for api,count in [('IDirect3DDevice9',119),('IDirect3D9',17)]:
    body=h.split('DECLARE_INTERFACE_('+api+',')[1].split('};')[0]
    methods=re.findall(r'STDMETHOD(?:_\((\w+),\s*(\w+)\)|\((\w+)\))\(THIS_?\s*([^)]*)\) PURE;',body)
    assert len(methods)==count,(api,len(methods))
    with open(api+'.inc','w') as f:
        for typ,n,m,params in methods:
            name=n or m
            params=params.replace('D3DPRIMITIVETYPE,','D3DPRIMITIVETYPE PrimitiveType,')
            if name=='MultiplyTransform':params='D3DTRANSFORMSTATETYPE State,CONST D3DMATRIX* Matrix'
            if name in ('SetLight','GetLight'):params+=' Light'
            args=','.join(re.findall(r'(\w+)\s*(?:,|$)',params))
            call=f'raw->{name}({args})'
            code=f'return {call};'
            if name=='QueryInterface':
                code=f'if(riid==__uuidof({api}) || riid==__uuidof(IUnknown)){{if(!ppvObj)return E_POINTER;*ppvObj=this;AddRef();return S_OK;}}'+code
            if name=='Release': code='return release();' if api=='IDirect3DDevice9' else 'auto r=raw->Release(); if(!r)delete this; return r;'
            if name=='CreateDevice':code=f'auto r={call}; if(SUCCEEDED(r) && *ppReturnedDeviceInterface)*ppReturnedDeviceInterface=new Device(*ppReturnedDeviceInterface); return r;'
            if name=='SetVertexShaderConstantF':code='if(pConstantData && StartRegister<256 && Vector4fCount<=256-StartRegister) memcpy(c[StartRegister],pConstantData,Vector4fCount*16);'+code
            if name=='SetPixelShaderConstantF':code='if(pConstantData && StartRegister<224 && Vector4fCount<=224-StartRegister) memcpy(pc[StartRegister],pConstantData,Vector4fCount*16);'+code
            if name=='SetVertexShader':code='vs=pShader;'+code
            if name=='SetRenderTarget':code='if(!RenderTargetIndex)target=pRenderTarget;'+code
            if name=='SetTransform':code='++transforms;'+code
            if name=='Reset':code=f'beforeReset();auto r={call};if(SUCCEEDED(r))afterReset();return r;'
            if name=='EndScene':code='show();if(!presents)endFrame();'+code
            if name=='Present':code='presents=true;endFrame();'+code
            if name=='SetRenderState':code='if((unsigned)State<256)rs[State]=Value;'+code
            if name=='SetStreamSource':code='if(!StreamNumber){vb=pStreamData;vbOffset=OffsetInBytes;vbStride=Stride;}if(StreamNumber<16){st[StreamNumber].b=pStreamData;st[StreamNumber].off=OffsetInBytes;st[StreamNumber].stride=Stride;}'+code
            if name=='SetIndices':code='ib=pIndexData;'+code
            if name=='CreateVertexShader':code=f'auto r={call};if(SUCCEEDED(r)&&ppShader&&*ppShader){{shaders[*ppShader]=parseVS(pFunction);keep(vsCode,*ppShader,pFunction);uvOut.erase(*ppShader);forgetVS(*ppShader);lightVS.erase(*ppShader);}}return r;'
            if name=='CreatePixelShader':code=f'auto r={call};if(SUCCEEDED(r)&&ppShader&&*ppShader){{keep(psCode,*ppShader,pFunction);colorSlots.erase(*ppShader);lightPS.erase(*ppShader);flashPS.erase(*ppShader);glowPS.erase(*ppShader);decalPS.erase(*ppShader);}}return r;'
            if name=='SetPixelShader':code='ps=pShader;'+code
            if name=='SetStreamSourceFreq':code='if(StreamNumber<16)st[StreamNumber].freq=Setting;'+code
            if name=='CreateVertexBuffer':code=f'auto r={call};if(SUCCEEDED(r)&&ppVertexBuffer&&*ppVertexBuffer)trackVB(*ppVertexBuffer,Length,Usage);return r;'
            if name=='CreateTexture':code=f'auto r={call};if(SUCCEEDED(r)&&ppTexture&&*ppTexture)newTexture(*ppTexture);return r;'
            if name=='SetTexture':code='if(Stage<16)tex[Stage]=pTexture;'+code
            if name in ('CreateStateBlock','BeginStateBlock'):code='++stateBlocks;'+code
            draw={'DrawIndexedPrimitive':'{BaseVertexIndex,startIndex,primCount,false}','DrawPrimitive':'{(INT)StartVertex,0,PrimitiveCount,false}','DrawIndexedPrimitiveUP':'{0,0,PrimitiveCount,true}','DrawPrimitiveUP':'{0,0,PrimitiveCount,true}'}
            if name=='DrawIndexedPrimitive':code='if(before(DrawKey'+draw[name]+'))return drawWorld(PrimitiveType,BaseVertexIndex,MinVertexIndex,NumVertices,startIndex,primCount);'+code
            elif name=='DrawPrimitive':code='if(before(DrawKey'+draw[name]+')&&decalDraw){drawDecal(PrimitiveType,(INT)StartVertex,0,PrimitiveCount,false);return D3D_OK;}'+code
            elif name in draw:code='before(DrawKey'+draw[name]+');'+code
            print(f'{typ or "HRESULT"} STDMETHODCALLTYPE {name}({params}) override {{ {code} }}',file=f)
with open('proxy.def','w') as f,open('forward.inc','w') as fw:
    print('LIBRARY d3d9\nEXPORTS\n Direct3DCreate9=_Make9@4 @37',file=f)
    for i,name in enumerate('D3DPERF_BeginEvent D3DPERF_EndEvent D3DPERF_GetStatus D3DPERF_QueryRepeatFrame D3DPERF_SetMarker D3DPERF_SetOptions D3DPERF_SetRegion DebugSetLevel DebugSetMute Direct3D9EnableMaximizedWindowedModeShim - Direct3DCreate9Ex remixapi_InitializeLibrary remixapi_RegisterCallbacks'.split(),27):
        if name!="-": print(f'#pragma comment(linker, "/export:{name}=di_remix.{name},@{i}")',file=fw)



