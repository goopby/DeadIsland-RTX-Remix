# lampshots.py NAME VIEW : for one direction: photo RTX off, RTX on as set, no lamps, and every nearby lamp alone. Saves shots/NAME_vVIEW.npz (small, linear light)
# Needs in rtx.conf: tonemappingMode 0, tonemappingEnabled False, saturation 1; in the ini: log_ms=300, lamp_log=1. The game must be in front.
import ctypes,sys,time,subprocess,re,os;import numpy as np;from PIL import ImageGrab;from solve import lin
G=os.environ['DI_GAME'] # the game folder;LOG=G+r'\DI-camera.log';INI=(G+r'\DI-camera.ini')
if __name__!='__main__':sys.argv=['x','x','0']
u=ctypes.windll.user32;k32=ctypes.windll.kernel32;u.SetProcessDPIAware();N,V=sys.argv[1],int(sys.argv[2]);REACH=float(sys.argv[3]) if len(sys.argv)>3 else 1.6
gp=int(subprocess.check_output(['powershell','-NoProfile','-c','(Get-Process DeadIslandGame).Id']))
def check():
    p=ctypes.c_ulong();u.GetWindowThreadProcessId(u.GetForegroundWindow(),ctypes.byref(p))
    if p.value!=gp:solo('');sys.exit('my test game is not in front')
def solo(v):k32.WritePrivateProfileStringW('filter','solo',v or None,INI)
def shot():check();return np.asarray(ImageGrab.grab(bbox=(0,0,2560,1440)).convert('RGB').resize((640,360),4),np.float32)
def avg(n=3):return lin(sum(shot() for _ in range(n))/n).astype(np.float32)
def key(v):check();u.keybd_event(v,u.MapVirtualKeyW(v,0),0,0);time.sleep(.09);u.keybd_event(v,u.MapVirtualKeyW(v,0),2,0)
def mode():m=re.findall(r'F9 -> (\w+)',open(LOG,errors='ignore').read());return m[-1]!='ORIGINAL' if m else True
def need(on):
    for _ in range(5):
        if mode()==on:return
        key(0x78);e=time.time()
        while mode()!=on and time.time()-e<1.2:time.sleep(.05)
    sys.exit('could not switch mode')
if __name__=='__main__':
    last=open(LOG,errors='ignore').read().split('lamps known')[-1];R=[(m[1],[float(x) for x in m[2].split()],float(m[3]),float(m[4])) for m in re.finditer(r'(spot|point|half)\s+p=\(([^)]*)\).*?range=(\d+) phi=([\d.]+)',last)]
    if not R:sys.exit('no lamps in the log')
    def rng(a,b):
        for k,v in(('lamp_from',a),('lamp_to',b)):k32.WritePrivateProfileStringW('filter',k,str(v),INI)
    W=2.5;t=time.time();solo('');rng(0,999);need(False);time.sleep(.9);off=avg();need(True);time.sleep(W+.5);on=avg();rng(0,0);time.sleep(W+1);none=avg(5);P,I,skip=[],[],0
    seen=lambda a:np.percentile((a-none).max(-1),99.5)>.0025
    for g in range(0,len(R),6):
        G6=range(g,min(g+6,len(R)));rng(g,G6[-1]+1);time.sleep(W);a=avg()
        if not seen(a):skip+=len(G6);continue
        for j in G6:
            rng(j,j+1);time.sleep(W);a=avg()
            if seen(a):P.append((a-none).astype(np.float16));I.append(R[j][1]+[R[j][2]])
    rng(0,999);os.makedirs('shots',exist_ok=True);L=np.array(P);np.savez_compressed('shots/%s_v%d.npz'%(N,V),off=off,on=on,none=none,lamps=L,info=np.array(I))
    m=on.max(-1)<.9;e=abs(none+L.astype(np.float32).sum(0)-on)[m].mean()/on[m].mean()
    print('view %d: %d of %d lamps show, sum of single lamps misses the full picture by %.0f%%, %.0f s'%(V,len(P),len(R),100*e,time.time()-t),flush=True)
