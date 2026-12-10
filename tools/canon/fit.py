import numpy as np
P=np.load('/tmp/canon/pairs.npy',allow_pickle=True).item()
K=np.linspace(0,1,41)
def basis(j):  # j (...,) -> (..., nK) hat weights
    x=np.clip(j,0,1)*(len(K)-1); i=np.minimum(x.astype(int),len(K)-2); f=x-i
    Bm=np.zeros(j.shape+(len(K),)); 
    np.put_along_axis(Bm,i[...,None],(1-f)[...,None],-1)
    idx=(i+1)[...,None]; prev=np.take_along_axis(Bm,idx,-1)
    np.put_along_axis(Bm,idx,prev+f[...,None],-1)
    return Bm
def fit(groups, iters=30):
    lin=np.concatenate([P[n][0] for n in groups]); jp=np.concatenate([P[n][1] for n in groups])
    m=(lin.min(1)>2e-4)
    lin,jp=lin[m],jp[m]
    Bm=basis(jp)  # N,3,nK
    t=K**2.2*0.4    # init Tinv
    A=np.eye(3)
    w=1/np.maximum(lin,3e-4)
    for it in range(iters):
        X=Bm@t   # N,3 = Tinv(jpeg)
        # solve A rows: lin_c ≈ X @ A_c  weighted, rows sum 1 enforced by param
        for c in range(3):
            # A_c = a; constraint sum=1: a2 = 1-a0-a1
            ww=w[:,c]
            Z=np.stack([X[:,0]-X[:,2],X[:,1]-X[:,2]],1)*ww[:,None]; y=(lin[:,c]-X[:,2])*ww
            a=np.linalg.lstsq(Z,y,rcond=None)[0]; A[c]=[a[0],a[1],1-a[0]-a[1]]
        # solve t: lin_c ≈ sum_d A[c,d] * Bm[:,d,:]@t
        rows=[];ys=[]
        for c in range(3):
            R=np.einsum('d,ndk->nk',A[c],Bm)*w[:,c:c+1]; rows.append(R); ys.append(lin[:,c]*w[:,c])
        R=np.concatenate(rows); y=np.concatenate(ys)
        # smoothness
        Ds=np.diff(np.eye(len(K)),2,axis=0)*30
        t=np.linalg.lstsq(np.vstack([R,Ds]),np.concatenate([y,np.zeros(len(Ds))]),rcond=None)[0]
        t[0]=max(t[0],0)
    pred=(Bm@t)@A.T
    err=np.median(np.abs(np.log((pred+1e-4)/(lin+1e-4))))
    return A,t,err,len(lin)
for name,g in [('all',range(9939,9945)),('wbshift',[9939,9940,9941]),('wb0',[9942,9943,9944])]+[(str(n),[n]) for n in range(9939,9945)]:
    A,t,err,N=fit(g)
    mid=np.interp(0.18,t,K)  # jpeg value for lin 0.18
    print(f'{name:8s} N={N:6d} err={err:.3f}  jpeg@lin.18={mid*255:5.1f}  Tinv(255)={t[-1]:.3f} Tinv(128)={np.interp(128/255,K,t):.4f} Tinv(64)={np.interp(64/255,K,t):.4f} Tinv(32)={np.interp(32/255,K,t):.5f}')
    if name in('all','wb0','wbshift'):
        print(np.round(A,3)); np.save(f'/tmp/canon/fit_{name}.npy',{'A':A,'t':t,'K':K},allow_pickle=True)
