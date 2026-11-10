import numpy as np, json, sys
from PIL import Image
from scipy import ndimage as nd
im=Image.open("source.jpg").convert("RGB"); A=np.array(im).astype(int)
F=json.load(open('frames.json'))
bg=np.array([249,243,232]); TH=int(sys.argv[1]) if len(sys.argv)>1 else 120
S=float(sys.argv[2]) if len(sys.argv)>2 else 0.5  # ponytail: guessed native pixel grid (~2px source); tweak if soft/blocky
D=np.abs(A-bg).sum(2)
# kill label tags: blue blobs touching top-left of each panel
blue=(A[...,2]>A[...,0]+50)&(A[...,2]>120)
lab,_=nd.label(nd.binary_dilation(blue,iterations=3))
for s in nd.find_objects(lab):
    if s[1].stop-s[1].start>35 and s[0].stop-s[0].start<26:
        D[s[0].start-1:s[0].stop+2, s[1].start-1:s[1].stop+2]=0
crops={};alpha={}
for k,v in F.items():
    crops[k]=[];alpha[k]=[]
    for b in v:
        x0,y0,x1,y1=b[0]-2,b[1]-2,b[2]+2,b[3]+2
        m=nd.binary_erosion(nd.binary_fill_holes(D[y0:y1,x0:x1]>TH),iterations=1)
        crops[k].append(A[y0:y1,x0:x1]); alpha[k].append(m)
px=np.concatenate([c[m] for k in crops for c,m in zip(crops[k],alpha[k])]).astype(np.uint8)
from scipy.cluster.vq import kmeans2
def ycc(p): p=p.astype(float); y=p@[.299,.587,.114]; return np.stack([y,3*(p[:,2]-y)*.564,3*(p[:,0]-y)*.713],1)
u=np.unique(px>>2,axis=0)*4+2          # dedupe so dark hair doesn't swamp rare accents
np.random.seed(0); cen,lb=kmeans2(ycc(u),32,minit='++',seed=0,iter=30)
lb_all=((ycc(px)[:,None]-cen[None])**2).sum(-1).argmin(1)
pal=np.array([px[lb_all==i].mean(0) if (lb_all==i).any() else [0,0,0] for i in range(32)]).round().astype(int)
def down(c,m):
    idx=((c[...,None,:]-pal[None,None])**2).sum(-1).argmin(-1)
    h,w=m.shape; H,W=round(h*S),round(w*S); out=np.full((H,W),-1)
    for y in range(H):
        for x in range(W):
            ys=slice(int(y/S),max(int((y+1)/S),int(y/S)+1)); xs=slice(int(x/S),max(int((x+1)/S),int(x/S)+1))
            mm=m[ys,xs]
            if mm.mean()>=0.5: out[y,x]=np.bincount(idx[ys,xs][mm]).argmax()
    out=np.pad(out,1,constant_values=-1)
    ring=nd.binary_dilation(out>=0)&(out<0)
    lum=(pal@[.299,.587,.114]); out[ring]=int(lum.argmin())   # crisp 1px dark outline
    ys,xs=np.where(out>=0); return out[ys.min():ys.max()+1, xs.min():xs.max()+1]
OUT={k:[down(c,m) for c,m in zip(crops[k],alpha[k])] for k in crops}
np.save('pal.npy',pal); np.save('out.npy',np.array([OUT],dtype=object),allow_pickle=True)
tiles=[]
for k,v in OUT.items():
    H=max(f.shape[0] for f in v); W=sum(f.shape[1]+4 for f in v)
    cv=np.full((H,W,3),[40,40,48],np.uint8); x=0
    for f in v:
        sub=cv[H-f.shape[0]:,x:x+f.shape[1]]; o=f>=0; sub[o]=pal[f[o]]; x+=f.shape[1]+4
    tiles.append(cv)
H=sum(t.shape[0]+4 for t in tiles); W=max(t.shape[1] for t in tiles)
sh=np.full((H,W,3),[40,40,48],np.uint8); y=0
for t in tiles: sh[y:y+t.shape[0],:t.shape[1]]=t; y+=t.shape[0]+4
Image.fromarray(sh).resize((W*4,H*4),Image.NEAREST).save('preview.png')
