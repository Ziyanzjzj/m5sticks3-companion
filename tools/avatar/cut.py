import numpy as np, json
from PIL import Image, ImageDraw
from scipy import ndimage as nd
im=Image.open('source.jpg').convert('RGB'); a=np.array(im).astype(int)
bg=np.array([249,243,232])
fg=np.abs(a-bg).sum(2)>70
# panels: name, x0,y0,x1,y1, label box w,h
P=[('idle',190,14,620,102),('walk',190,108,620,184),('happy',190,190,620,270),('sad',190,276,620,358),
   ('sleep',632,14,903,102),('angry',632,108,903,184),('eat',632,190,903,270),('wag',632,280,903,368),
   ('sit',914,14,1204,102),('headphone',914,112,1204,205),('coding',914,212,1204,290),('pet',914,296,1204,404)]
def label_mask(sub, rgb):
    r,g,b=rgb[...,0],rgb[...,1],rgb[...,2]
    blue=(b>r+50)&(b>120)&(r<140)
    lab,n=nd.label(nd.binary_dilation(blue,iterations=2))
    out=np.zeros_like(sub)
    for i,s in enumerate(nd.find_objects(lab)):
        h=s[0].stop-s[0].start;w=s[1].stop-s[1].start
        if s[0].start<12 and h<26 and w>35: out[s[0].start:s[0].stop+2, s[1].start:s[1].stop+2]=1
    return out
res={}
vis=im.copy(); dr=ImageDraw.Draw(vis)
for name,x0,y0,x1,y1 in P:
    sub=fg[y0:y1,x0:x1].copy(); rgb=a[y0:y1,x0:x1]
    sub&=~label_mask(sub,rgb).astype(bool)
    sub=nd.binary_opening(sub,iterations=1)
    sub[:2]=sub[-2:]=0; sub[:,:2]=sub[:,-2:]=0
    col=sub.sum(0)>0
    segs=[];x=0;W=len(col)
    while x<W:
        if col[x]:
            s=x
            while x<W and (col[x:x+4].any()): x+=1
            segs.append([s,x])
        x+=1
    big=[s for s in segs if s[1]-s[0]>=25]
    small=[s for s in segs if s[1]-s[0]<25]
    for s in small:  # merge effects into nearest sprite
        j=min(range(len(big)),key=lambda k:min(abs(big[k][0]-s[1]),abs(s[0]-big[k][1])))
        big[j]=[min(big[j][0],s[0]),max(big[j][1],s[1])]
    boxes=[]
    for s0,s1 in big:
        rows=np.where(sub[:,s0:s1].any(1))[0]
        b=(int(x0+s0),int(y0+rows[0]),int(x0+s1),int(y0+rows[-1]+1)); boxes.append(b); dr.rectangle(b,outline=(255,0,0))
    res[name]=boxes
    print(name,len(boxes),[ (b[2]-b[0],b[3]-b[1]) for b in boxes])
json.dump(res,open('frames.json','w')); vis.save('cut.png')
