import re,numpy as np
def load(d):
    out=[]
    for l in open(d+'/geo.txt'):
        a=re.search(r' m=([^ ]+)',l);m=re.search(r'v=(.*)',l)
        if not a or not m:continue
        M=np.array([float(x) for x in a[1].strip(',').split(',')]).reshape(4,3)
        v=np.array([[int(y) for y in x.split(',')] for x in m[1].strip().split(';') if x.count(',')==3],float)
        if len(v)<3:continue
        s=.125 # the game scales mesh coordinates by 1/8
        h=re.match(r'obj draw=(\d+).*? vs=(\d+) ps=(\d+)',l);out.append((tuple(map(int,h.groups())),(v[:,:3]*s)@M[:3]+M[3]))
    return out
