# solve.py: light adds up, so original = everything-off + sum(lamp photo x gain). Finds the gains (>=0, separately for red, green, blue).
import numpy as np
def lin(a):a=a/255.;return np.where(a<=.04045,a/12.92,((a+.055)/1.055)**2.4)
def enc(l):l=np.clip(l,0,1);return np.where(l<=.0031308,l*12.92,1.055*l**(1/2.4)-.055)*255
L=np.array([.2126,.7152,.0722])
def ungrey(o,s=.7): # the game's last pass mixes 30% grey into its picture; take it out again
    g=(o@L)[...,None];return np.maximum(0,(o-(1-s)*g)/s)
def nnls(A,b,n=4000): # projected accelerated descent on the normal equations
    H=A.T@A;c=A.T@b;d=np.sqrt(np.maximum(np.diag(H),1e-12));H=H/d/d[:,None];c=c/d;st=1/np.linalg.eigvalsh(H)[-1];x=y=np.zeros(len(c));t=1
    for _ in range(n):
        z=np.maximum(0,y-st*(H@y-c));u=(1+np.sqrt(1+4*t*t))/2;y=z+(t-1)/u*(z-x);x,t=z,u
    return x/d
def solve(target,base,lamps,mask,pull=.02,rounds=6):
    """target,base: pixels x 3; lamps: lamps x pixels x 3 (linear). Weights follow what the eye sees; outliers (wrong textures, shadows) count less."""
    G=np.zeros((len(lamps),3))
    for c in range(3):
        A=lamps[:,mask,c].T;b=(target-base)[mask,c];w0=1/(target[mask,c]+.004);w=w0.copy();reg=pull*np.sqrt(len(b)*np.mean((A*w0[:,None])**2,axis=0)+1e-9)
        for _ in range(rounds):
            g=nnls(np.vstack([A*w[:,None],np.diag(reg)]),np.concatenate([b*w,reg]));e=abs(A@g-b)*w0;w=w0/np.sqrt(1+(e/.35)**2)
        G[:,c]=g
    return G
def score(a,b,mask):
    d=abs(enc(a)-enc(b))[mask].mean();s=((a@L)[mask].mean())/((b@L)[mask].mean());return d,s
if __name__=='__main__':
    r=np.random.default_rng(1);n=160*90;k=12;yy,xx=np.divmod(np.arange(n),160);alb=r.uniform(.05,.6,(n//60+1,3))[np.arange(n)//60]
    P=np.stack([alb*(np.exp(-((xx-r.uniform(0,160))**2+(yy-r.uniform(0,90))**2)/(2*r.uniform(12,40)**2)))[:,None]*r.uniform(.05,.6) for _ in range(k)])
    true=r.uniform(0,3,(k,3))*(r.uniform(0,1,(k,1))>.25);base=np.full((n,3),.002);t=base+np.einsum('kpc,kc->pc',P,true)
    noisy=lin(np.round(enc(P+base)))-lin(np.round(enc(base)));obs=lin(np.round(enc(t*np.where(r.uniform(0,1,(n,1))<.12,r.uniform(.3,2),1)))) # 8-bit photos, 12% wrong pixels
    m=obs.max(1)<.95;g=solve(obs,base,noisy,m);print('gain error, median %.3f worst %.3f of a range of 3'%(np.median(abs(g-true)),abs(g-true).max()))
    fit=base+np.einsum('kpc,kc->pc',noisy,g);print('picture difference (0-255) before %.1f after %.1f'%(score(base+noisy.sum(0),t,m)[0],score(fit,t,m)[0]))
    x=r.uniform(0,1,(50,3));print('grey pass undone, worst error %.1e'%abs(ungrey(.7*x+.3*(x@L)[:,None])-x).max())
