import numpy as np
from PIL import Image
D='/mnt/user-data/uploads/EOS_DIGITAL/DCIM/100EOS5D/'
out={}
for n in range(9939,9945):
    raw=np.load(f'/tmp/canon/raw_{n}.npy').astype(np.float32)/65535
    j=np.asarray(Image.open(D+f'IMG_{n}.JPG').convert('RGB').resize((2808,1872),Image.BOX)).astype(np.float32)/255
    jl=np.log(j.mean(2)+.01)[200:1600,200:2500]
    best=None
    for dy in range(0,5):
        for dx in range(0,10):
            rl=np.log(raw[dy:dy+1872,dx:dx+2808].mean(2)+.001)[200:1600,200:2500]
            c=np.corrcoef(jl.ravel()[::7],rl.ravel()[::7])[0,1]
            if best is None or c>best[0]: best=(c,dx,dy)
    c,dx,dy=best; r=raw[dy:dy+1872,dx:dx+2808]
    # block 8x8 stats
    B=8; h,w=1872//B,2808//B
    def blk(a): return a[:h*B,:w*B].reshape(h,B,w,B,3)
    rb=blk(r); jb=blk(j)
    rm=rb.mean((1,3)); jm=jb.mean((1,3))
    # uniformity: std of raw log within block
    rs=(np.log(rb.mean(-1)+1e-4)).std((1,3))
    ok=(rs<0.04)&(jb.max((1,3,4))<0.985)&(rb.max((1,3,4))<0.97)
    print(n,'offset',dx,dy,'corr %.4f'%c,'uniform blocks',ok.sum())
    out[n]=(rm[ok],jm[ok])
    Image.fromarray((j*255).astype(np.uint8)).resize((468,312)).save(f'/tmp/canon/th_{n}.jpg')
np.save('/tmp/canon/pairs.npy',out,allow_pickle=True)
