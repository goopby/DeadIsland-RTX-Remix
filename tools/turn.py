# turn.py X Y: turn my test game by mouse counts (130 = one view step)
import sys,time;x,y=int(sys.argv[1]),int(sys.argv[2]);from lampshots import u,check
x,y=x,y;n=max(1,max(abs(x),abs(y))//13)
for i in range(n):check();u.mouse_event(1,(x*(i+1)//n)-(x*i//n),(y*(i+1)//n)-(y*i//n),0,0);time.sleep(.015)
