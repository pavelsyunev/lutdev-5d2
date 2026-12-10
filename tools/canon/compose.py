# compose.py spk.cube out.cub title [lin_scale]
import sys, numpy as np
exec(open('/tmp/lutcmp/cmp.py').read().split('lut=load(sys.argv[1])')[0])
d=np.load('/tmp/canon/canon_inv.npy',allow_pickle=True).item(); A,t,K=d['A'],d['t'],d['K']
spk=load(sys.argv[1]); out=sys.argv[2]; title=sys.argv[3]
white=t[-1]
def enc(c): c=np.clip(c,0,1); return np.where(c<=0.0031308,12.92*c,1.055*c**(1/2.4)-0.055)
n=33; g=np.linspace(0,1,n); B,G,R=np.meshgrid(g,g,g,indexing='ij'); j=np.stack([R,G,B],-1).reshape(-1,3)
lin=np.interp(j,K,t)@A.T
lin=np.maximum(lin,0)/white          # Canon white -> 1.0 (= 3.14 stops over grey for spektra)
o=tetra(spk,enc(lin))
with open(out,'w',newline='\n') as f:
    f.write(f'TITLE "{title}"\n# spektrafilm (GPLv3) film+print, input = Canon 5D2 JPEG (Standard) undone to scene light, measured from RAW+JPEG pairs IMG_9939-9944\nLUT_3D_SIZE {n}\n')
    for a in np.clip(o,0,1): f.write('%.6f %.6f %.6f\n'%tuple(a))
