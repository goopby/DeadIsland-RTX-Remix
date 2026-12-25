# around.py NAME: flicker standing still in 8 directions (2.5 s each), flickering spots in magenta
import ctypes,sys,time,subprocess;import numpy as np;from PIL import ImageGrab,Image
u=ctypes.windll.user32;u.SetProcessDPIAware();N=sys.argv[1]
gp=int(subprocess.check_output(['powershell','-NoProfile','-c','(Get-Process DeadIslandGame).Id']))
def front():
    p=ctypes.c_ulong();u.GetWindowThreadProcessId(u.GetForegroundWindow(),ctypes.byref(p));return p.value==gp
P=[]
for v in range(8):
    F=[];t=time.time()
    while time.time()-t<2.5:
        if not front():sys.exit('lost the game window')
        F.append(np.asarray(ImageGrab.grab(bbox=(0,0,2560,1440)).convert('RGB').reduce(5),np.float32))
    g=np.stack(F).mean(3);rel=g/(g.mean(0)+6);up=rel[1:-1]-rel[:-2];d=rel[1:-1]-rel[2:];f=((np.sign(up)==np.sign(d))&(np.minimum(abs(up),abs(d))>.12)).mean(0)
    k=np.ones(f.shape,bool);k[:150,400:]=0;k[200:,420:]=0;f=f*k
    print('view',v,'frames',len(F),'flickering %.2f%%'%(100*(f>.04).sum()/k.sum()),'whole picture swing %.1f%%'%(100*np.ptp(g.mean((1,2)))/g.mean()))
    hot=np.clip(f*6,0,1)[...,None];b=(F[-1]/255)**.6*255;P.append((b*(1-hot)+np.array([255,0,255])*hot).astype(np.uint8))
    for i in range(10):u.mouse_event(1,-13,0,0,0);time.sleep(.02)
    time.sleep(1)
Image.fromarray(np.concatenate([np.concatenate(P[i:i+2],1) for i in range(0,8,2)])).save('around_%s.png'%N)
