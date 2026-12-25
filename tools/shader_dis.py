import ctypes as C,sys,glob
d=C.WinDLL('d3dcompiler_47')
for f in glob.glob(sys.argv[1]+'/*.bin'):
    b=open(f,'rb').read();o=C.c_void_p()
    if d.D3DDisassemble(b,C.c_size_t(len(b)),0,None,C.byref(o)): print('fail',f);continue
    vt=C.cast(C.cast(o,C.POINTER(C.c_void_p))[0],C.POINTER(C.c_void_p))
    p=C.WINFUNCTYPE(C.c_void_p,C.c_void_p)(vt[3])(o); n=C.WINFUNCTYPE(C.c_size_t,C.c_void_p)(vt[4])(o)
    open(f[:-4]+'.asm','wb').write(C.string_at(p,n))
