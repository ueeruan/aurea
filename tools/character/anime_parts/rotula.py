# rotula.py: o professor marca cada ilustração (inteira + zoom na cabeça). Saída: data/<id>_{f,h}.jpg (512) e .npz (p: 14×256×256 u8)
from prof import *; import cv2,glob,time
# 0 fundo 1 cabelo 2 acessório da cabeça 3 rosto 4 olhos 5 óculos 6 orelha 7 boca 8 pescoço 9 roupa 10 braço/mão 11 perna/pé 12 rabo/asa/objeto 13 nariz
G=[1,2,3,4,5,6,2,13,7,8,9,9,10,9,11,11,12,12,12]; K=14
m=load()
@torch.inference_mode()
def probs(a):
    # a: quadrado uint8 RGB qualquer lado → 14×256×256
    x=torch.from_numpy(cv2.resize(a,(1024,1024),interpolation=cv2.INTER_AREA if a.shape[0]>1024 else cv2.INTER_CUBIC)).cuda().permute(2,0,1)[None].float()
    x=(x-torch.tensor([123.675,116.28,103.53],device='cuda')[None,:,None,None])/torch.tensor([58.395,57.12,57.375],device='cuda')[None,:,None,None]
    with torch.autocast('cuda',dtype=torch.bfloat16): l=m(x)[0][0]
    p=torch.sigmoid(l.float()); o=torch.zeros(K,*p.shape[1:],device='cuda')
    for i,g in enumerate(G): o[g]=torch.maximum(o[g],p[i])
    o[0]=1-o[1:].amax(0); return o/o.sum(0).clamp(min=1e-4)
def square(a):
    h,w=a.shape[:2]; s=max(h,w); o=np.full((s,s,3),255,np.uint8); o[(s-h)//2:(s-h)//2+h,(s-w)//2:(s-w)//2+w]=a; return o
def crop(a,cx,cy,s):
    x0,y0=int(cx-s/2),int(cy-s/2); s=int(s); M=np.float32([[1,0,-x0],[0,1,-y0]]); return cv2.warpAffine(a,M,(s,s),borderMode=cv2.BORDER_REPLICATE)
def save(n,a,p):
    cv2.imwrite(f'{B}/data/{n}.jpg',cv2.cvtColor(cv2.resize(a,(512,512),interpolation=cv2.INTER_AREA if a.shape[0]>512 else cv2.INTER_CUBIC),cv2.COLOR_RGB2BGR),[1,95])
    np.savez_compressed(f'{B}/data/{n}.npz',p=(p*255+.5).byte().cpu().numpy())
idle=0; n=0; t0=time.time()
while True:
    todo=[p for p in sorted(glob.glob(B+'/img/*.jpg')) if not os.path.exists(f'{B}/data/{os.path.basename(p)[:-4]}.ok')]
    if not todo:
        if len(glob.glob(B+'/dl/shards/*.ok'))>=14: break
        time.sleep(10); continue
    for f in todo:
        i=os.path.basename(f)[:-4]; a=cv2.imread(f)
        if a is None: continue          # ainda sendo gravada
        a=square(cv2.cvtColor(a,cv2.COLOR_BGR2RGB)); p=probs(a); save(i+'_f',a,p)
        k=p.argmax(0); face=((k==3)|(k==4)|(k==7)|(k==13)).byte().cpu().numpy(); c,l,st,_=cv2.connectedComponentsWithStats(face)
        if c>1:
            j=1+int(st[1:,4].argmax()); x,y,w,h,ar=st[j]
            if ar>60:
                q=a.shape[0]/256; s=2.6*max(w,h)*q
                if s<.8*a.shape[0]: b=crop(a,(x+w/2)*q,(y+h/2-.12*h)*q,s); save(i+'_h',b,probs(b))
        open(f'{B}/data/{i}.ok','w').close(); n+=1
        if n%50==0: print(n,round((time.time()-t0)/n,2),'s/img',flush=True)
print('fim',n)
