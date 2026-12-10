import sys, numpy as np
sys.path.insert(0,'/tmp/lutcmp'); 
exec(open('/tmp/lutcmp/cmp.py').read().split('lut=load(sys.argv[1])')[0])
def s2l(c): c=np.clip(c,0,1); return np.where(c<=0.04045,c/12.92,((c+0.055)/1.055)**2.4)
def l2s(c): c=np.clip(c,0,1); return np.where(c<=0.0031308,12.92*c,1.055*c**(1/2.4)-0.055)
M1=np.array([[0.4122214708,0.5363325363,0.0514459929],[0.2119034982,0.6806995451,0.1073969566],[0.0883024619,0.2817188376,0.6299787005]])
M2=np.array([[0.2104542553,0.7936177850,-0.0040720468],[1.9779984951,-2.4285922050,0.4505937099],[0.0259040371,0.7827717662,-0.8086757660]])
def ok(rgb): return np.cbrt(s2l(rgb)@M1.T)@M2.T
def unok(lab): return l2s((np.linalg.inv(M2)@lab.T).T**3@np.linalg.inv(M1).T)
src,dst,aL,aC,title=sys.argv[1],sys.argv[2],float(sys.argv[3]),float(sys.argv[4]),sys.argv[5]
L=load(src); n=L.shape[0]; g=np.linspace(0,1,n)
B,G,R=np.meshgrid(g,g,g,indexing='ij'); x=np.stack([R,G,B],-1).reshape(-1,3); y=L.reshape(-1,3)
X=ok(x); Y=ok(y)
Lo=X[:,0]+aL*(Y[:,0]-X[:,0])
Cx=np.hypot(X[:,1],X[:,2]); Cy=np.hypot(Y[:,1],Y[:,2])
Ct=Cx+aC*(Cy-Cx)
k=np.where(Cy>1e-6,Ct/np.maximum(Cy,1e-6),0)
# hue: from film where chroma is meaningful
o=np.stack([Lo,X[:,1]+aC*(Y[:,1]-X[:,1]),X[:,2]+aC*(Y[:,2]-X[:,2])],1)
def ing(lab):
    r=(np.linalg.inv(M2)@lab.T).T**3@np.linalg.inv(M1).T
    return np.all((r>=-1e-4)&(r<=1+1e-4),1)
lo=np.zeros(len(o)); hi=np.ones(len(o)); good=ing(o); lo[good]=1
for _ in range(30):
    mid=(lo+hi)/2; t=o.copy(); t[:,1:]*=mid[:,None]; okm=ing(t)
    lo=np.where(okm,mid,lo); hi=np.where(okm,hi,mid)
o[:,1:]*=lo[:,None]
out=np.clip(unok(o),0,1)
with open(dst,'w',newline='\n') as f:
    f.write(f'TITLE "{title}"\n# Portra 400 + Portra Endura (spektrafilm, GPLv3), blended toward the input in Oklab: lightness {aL}, chroma {aC}\nLUT_3D_SIZE {n}\n')
    for a in out: f.write('%.6f %.6f %.6f\n'%tuple(a))
