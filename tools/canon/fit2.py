import numpy as np
exec(open('/tmp/canon/fit.py').read().split('def fit(')[0])
def fit(groups, diag=False, iters=60, A0=None, t0=None, fixAT=False):
    L=[];J=[];G=[]
    for gi,n in enumerate(groups):
        lin,jp=P[n]; m=lin.min(1)>2e-4; L.append(lin[m]); J.append(jp[m]); G.append(np.full(m.sum(),gi))
    lin=np.concatenate(L); jp=np.concatenate(J); gid=np.concatenate(G)
    Bm=basis(jp); t=K**2.2*0.4 if t0 is None else t0.copy(); A=np.eye(3) if A0 is None else A0.copy()
    S=np.ones((len(groups),3))
    for it in range(iters):
        s=S[gid]  # N,3 per-image per-channel scale
        lin_n=lin/s; w=1/np.maximum(lin_n,3e-4)
        if not fixAT:
          X=Bm@t
          for c in range(3):
            ww=w[:,c]; Z=np.stack([X[:,0]-X[:,2],X[:,1]-X[:,2]],1)*ww[:,None]; y=(lin_n[:,c]-X[:,2])*ww
            a=np.linalg.lstsq(Z,y,rcond=None)[0]; A[c]=[a[0],a[1],1-a[0]-a[1]]
          R=np.concatenate([np.einsum('d,ndk->nk',A[c],Bm)*w[:,c:c+1] for c in range(3)]); y=np.concatenate([lin_n[:,c]*w[:,c] for c in range(3)])
          Ds=np.diff(np.eye(len(K)),2,axis=0)*30
          t=np.linalg.lstsq(np.vstack([R,Ds]),np.concatenate([y,np.zeros(len(Ds))]),rcond=None)[0]
        pred=(Bm@t)@A.T
        for gi in range(len(groups)):
            m=gid==gi
            r=np.median(np.log(np.maximum(lin[m],1e-5)/np.maximum(pred[m],1e-5)),0)
            S[gi]=np.exp(r) if diag else np.exp(r.mean())
        if not diag and not fixAT: S/=np.exp(np.log(S[:,0]).mean())
    pred=(Bm@t)@A.T*S[gid]
    err=np.median(np.abs(np.log((pred+1e-4)/(lin+1e-4))))
    return A,t,S,err
A,t,S,err=fit([9942,9943,9944])
print('wb0 err %.4f'%err, 'scales',np.round(S[:,0],3)); print(np.round(A,3))
for v in (8,16,32,64,96,128,160,192,224,255): print(v, '%.5f'%np.interp(v/255,K,t), 'stops vs .18: %+.2f'%np.log2(max(np.interp(v/255,K,t),1e-6)/ (np.interp(0.18,t,K) and 0.18)))
print('monotone', np.all(np.diff(t)>0))
np.save('/tmp/canon/fit_wb0.npy',{'A':A,'t':t,'K':K},allow_pickle=True)
A2,t2,S2,err2=fit([9939,9940,9941],diag=True,A0=A,t0=t,fixAT=True)
print('wbshift with wb0 A,T + per-channel gains err %.4f'%err2); print(np.round(S2/S2[:,1:2],3), 'gscale',np.round(S2[:,1],3))
A3,t3,S3,err3=fit(list(range(9939,9945)),diag=True,A0=A,t0=t)
print('all, diag gains err %.4f'%err3); print(np.round(A3,3)); print(np.round(S3/S3[:,1:2],3))
