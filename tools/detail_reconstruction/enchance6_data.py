# Dados da v6: so material com licenca que permite uso comercial (dominio publico, CC0, CC BY). Uso: dados.py N semente
import sys,os
ROOT=os.path.abspath(os.path.join(os.path.dirname(__file__),"..",".."))+"/"
import cv2 as cv, numpy as np, subprocess, sys, os, time, random, torch
from concurrent.futures import ThreadPoolExecutor
from enchance6_motion import fuse
from PIL import Image, ImageDraw, ImageFont
cv.setNumThreads(1); B=ROOT+'build/'; G=B+'golden/src/'; O=B+'enchance-v6/dados/'; os.makedirs(O,exist_ok=True)
IM=[G+'i4/'+x for x in 'owla.jpg durer.jpg vang.jpg lincoln.jpg remb.jpg doug.jpg buda2.jpg irisk.jpg m74.jpg hureye.jpg gal14.jpg matt.jpg ring.jpg saturn.jpg dand.jpg coin.jpg'.split()]+[G+'i3/'+x for x in 'mona.jpg pearl.jpg wave.jpg'.split()]+[G+'i/'+x for x in 'eye1.jpg eye5.jpg fern.jpg naut2.jpg stair2.jpg bolt.jpg delta2.jpg foetus.jpg adam.jpg vitruv.jpg eva.jpg tree.jpg n_apollo.jpg n_carina.jpg n_hurr2.jpg n_rise.jpg n_sunf.jpg'.split()]
PESO={'owla':4,'durer':2,'lincoln':2,'remb':2,'doug':2,'pearl':2,'eye1':4,'eye5':4,'dand':2,'fern':2,'adam':2,'stair2':2,'eva':2}
VD=[(B+'adaptive-detail/neymar/neymar-rio-original.ogv',(1.5,2.0)),(G+'v/w_flower.webm',(1.5,2.0)),(G+'v/w_rose.webm',(1.5,2.0))]
F12,S=12,512
FONTES=[f'C:/Windows/Fonts/{f}' for f in ('arialbd.ttf','impact.ttf','georgiab.ttf','segoeuib.ttf','timesbd.ttf','verdanab.ttf','consolab.ttf') if os.path.exists('C:/Windows/Fonts/'+f)]
_c={}
def img(p):
    if p not in _c: _c[p]=cv.imread(p)
    return _c[p]
def patch(r,size):
    while True:
        p=r.choices(IM,[PESO.get(os.path.basename(x).split('.')[0],1) for x in IM])[0]; i=img(p); h,w=i.shape[:2]
        k=r.uniform(max(.3,size/min(h,w)+1e-3),1.) if size<min(h,w) else 0
        if not k: continue
        n=int(size/k); y,x=r.randrange(h-n+1),r.randrange(w-n+1); c=cv.resize(i[y:y+n,x:x+n],(size,size),interpolation=cv.INTER_AREA)
        if r.random()<.15 or c.std()>12: break
    if r.random()<.5: c=c[:,::-1].copy()
    return c
def texto(im,r):
    p=Image.fromarray(im[...,::-1]); d=ImageDraw.Draw(p); H=im.shape[0]
    for _ in range(r.randrange(1,5)):
        t=''.join(r.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ãçéõ!?%') for _ in range(r.randrange(3,14)))
        c=tuple(r.choice([(255,255,255),(10,10,10),(r.randrange(256),r.randrange(256),r.randrange(256))])); o=(0,0,0) if sum(c)>380 else (255,255,255)
        d.text((r.randrange(-20,H-100),r.randrange(0,H-40)),t,font=ImageFont.truetype(r.choice(FONTES),r.randrange(16,90)),fill=c,stroke_width=r.choice([0,0,2,4]),stroke_fill=o)
    return np.array(p)[...,::-1].copy()
def sintetico(r):
    M=720; bg=patch(r,M); 
    if r.random()<.25: bg=texto(bg,r)
    fg=patch(r,M) if r.random()<.5 else None
    if fg is not None and r.random()<.3: fg=texto(fg,r)
    def traj():
        sp=r.choice([0,1,3,8,16]); return [r.uniform(-sp,sp),r.uniform(-sp,sp),r.gauss(0,.35) if r.random()<.5 else 0,1+(r.gauss(0,.004) if r.random()<.5 else 0),r.uniform(0,.6)*sp/4]
    a,b=traj(),traj(); mask=None
    if fg is not None:
        mask=np.zeros((M,M),np.float32); pts=cv.ellipse2Poly((M//2+r.randrange(-90,90),M//2+r.randrange(-90,90)),(r.randrange(60,200),r.randrange(60,200)),r.randrange(180),0,360,r.choice([8,30,60,90])); cv.fillPoly(mask,[pts],1.); mask=cv.GaussianBlur(mask,(0,0),r.choice([.6,1.,2.5]))
    fr=[]
    for t in range(F12):
        def w(im,q):
            u=t-F12/2+.5; A=cv.getRotationMatrix2D((M/2,M/2),q[2]*u,q[3]**u); A[:,2]+=[q[0]*u+q[4]*np.sin(u*1.7)-(M-S)/2,q[1]*u+q[4]*np.cos(u*2.3)-(M-S)/2]; return cv.warpAffine(im,A,(S,S),flags=cv.INTER_CUBIC,borderMode=cv.BORDER_REFLECT)
        f=w(bg,a).astype(np.float32)
        if fg is not None: m=w(mask,b)[...,None]; f=f*(1-m)+w(fg,b)*m
        fr.append(np.clip(f,0,255).astype(np.uint8))
    return fr
def real(r):
    p,(k0,k1)=r.choices(VD,[6,1,1])[0]; k=r.uniform(k0,k1); c=cv.VideoCapture(p); n=int(c.get(7)) or 780; W,H=int(c.get(3)),int(c.get(4)); k=min(k,H/S); z=int(S*k); c.set(1,r.randrange(max(1,n-F12-2))); y,x=r.randrange(H-z+1),r.randrange(W-z+1); fr=[]
    for _ in range(F12):
        ok,i=c.read()
        if not ok: return sintetico(r)
        fr.append(cv.resize(i[y:y+z,x:x+z],(S,S),interpolation=cv.INTER_AREA))
    return fr
def codec(fr,r,crf,cod):
    h,w=fr[0].shape[:2]; raw=np.stack(fr).tobytes(); pre=r.choice(['ultrafast','veryfast','veryfast','medium']) if cod=='libx264' else 'veryfast'
    a=['ffmpeg','-v','error','-threads','1','-f','rawvideo','-pix_fmt','bgr24','-s',f'{w}x{h}','-r','30','-i','-','-c:v',cod,'-pix_fmt','yuv420p','-preset',pre,'-crf',str(crf)]+(['-x265-params','log-level=error:pools=1'] if cod=='libx265' else [])+['-f','matroska','-']
    e=subprocess.run(a,input=raw,capture_output=True,check=True).stdout
    d=subprocess.run(['ffmpeg','-v','error','-threads','1','-i','-','-f','rawvideo','-pix_fmt','bgr24','-'],input=e,capture_output=True,check=True).stdout
    o=np.frombuffer(d,np.uint8); return list(o[:len(o)//(h*w*3)*(h*w*3)].reshape(-1,h,w,3))
def um(seed):
    r=random.Random(seed)
    try:
        hr=real(r) if r.random()<.25 else sintetico(r); g=r.choice([0,0,0,1.5,3,6]); rn=np.random.default_rng(seed); lo=S//2
        x=hr
        if r.random()<.45: s=r.uniform(.4,1.3); x=[cv.GaussianBlur(f,(0,0),s*2) for f in x]
        ip=r.choice([cv.INTER_AREA,cv.INTER_AREA,cv.INTER_LINEAR,cv.INTER_CUBIC])
        if r.random()<.35: m=int(lo*r.uniform(.5,.9)); x=[cv.resize(f,(m,m),interpolation=cv.INTER_AREA) for f in x]
        x=[cv.resize(f,(lo,lo),interpolation=ip if f.shape[0]>lo else cv.INTER_CUBIC) for f in x]
        if g: x=[np.clip(f+rn.normal(0,g,f.shape),0,255).astype(np.uint8) for f in x]
        q=r.random()
        if q<.93: x=codec(x,r,r.randrange(18,35),r.choices(['libx264','libx265'],[4,1])[0])
        if q<.28: x=codec(x,r,r.randrange(20,32),'libx264')
        if len(x)!=F12: return None
        t=r.randrange(3,F12-3); return hr[t],x[t],[x[t-1],x[t+1],x[t-2],x[t+2]]
    except Exception as e: return None
if __name__=='__main__':
    N,s0=int(sys.argv[1]),int(sys.argv[2]); t0=time.time(); L=S//2
    hr=np.lib.format.open_memmap(O+f'hr{s0}.npy','w+',np.uint8,(N,S,S,3)); lr=np.lib.format.open_memmap(O+f'lr{s0}.npy','w+',np.uint8,(N,3,L,L,3)); k=0
    with ThreadPoolExecutor(7) as ex:
        for lote in range(0,N*2,56):
            ok=[z for z in ex.map(um,range(s0*100000+lote,s0*100000+lote+56)) if z]
            for i in range(0,len(ok),8):
                p=ok[i:i+8]; T=lambda a:torch.from_numpy(np.stack(a)[...,::-1].copy()).cuda().permute(0,3,1,2).float()/255
                cur=T([z[1] for z in p]); nb=[T([z[2][j] for z in p]) for j in range(4)]
                with torch.inference_mode(): a2=fuse(cur,[(nb[0],1),(nb[1],1)]); a4=fuse(cur,[(nb[0],1),(nb[1],1),(nb[2],2),(nb[3],2)])
                U=lambda x:(x*255).round().clamp(0,255).byte().permute(0,2,3,1).cpu().numpy()
                for z,c,a,b in zip(p,U(cur),U(a2),U(a4)):
                    if k<N: hr[k]=z[0][...,::-1]; lr[k,0],lr[k,1],lr[k,2]=c,a,b; k+=1
            print(k,round(time.time()-t0),flush=True)
            while os.path.exists(B+'ui20/medindo.flag'): time.sleep(3)
            if k>=N: break
