import torch,torch.nn.functional as F,numpy as np,cv2,glob,os,sys,time,random,math,copy
sys.path.insert(0,os.path.dirname(__file__)); from rede import Parts,K
import os; B=os.environ.get('AUREA_PARTS_WORK','build/l2dia')
class D(torch.utils.data.Dataset):
    def __init__(s,f): s.f=f
    def __len__(s): return len(s.f)
    def __getitem__(s,i):
        f=s.f[i]; a=cv2.cvtColor(cv2.imread(f),cv2.COLOR_BGR2RGB); return torch.from_numpy(a),torch.from_numpy(np.load(f[:-4]+'.npz')['p'])
def rnd(b,lo,hi,*s): return torch.rand(b,*(s or (1,1,1)),device='cuda')*(hi-lo)+lo
@torch.no_grad()
def aug(x,p):
    # x: B×3×512×512 0..1, p: B×K×256×256
    b=x.shape[0]
    s=torch.exp(rnd(b,math.log(.6),math.log(1.5),1)[:,0]); a=torch.randn(b,device='cuda')*.22; fl=(torch.rand(b,device='cuda')<.5).float()*2-1; t=rnd(b,-.25,.25,2)
    M=torch.stack([torch.stack([s*a.cos()*fl,-s*a.sin(),t[:,0]],1),torch.stack([s*a.sin()*fl,s*a.cos(),t[:,1]],1)],1)
    bg=(1-p.sum(1,keepdim=True)).clamp(0,1); out_white=torch.rand(b,1,1,1,device='cuda')
    x=F.grid_sample(x,F.affine_grid(M,x.shape,align_corners=False),mode='bilinear',padding_mode='border',align_corners=False)
    ins=F.grid_sample(torch.ones(b,1,256,256,device='cuda'),F.affine_grid(M,(b,1,256,256),align_corners=False),align_corners=False)
    p=F.grid_sample(p,F.affine_grid(M,p.shape,align_corners=False),mode='bilinear',padding_mode='border',align_corners=False)
    P=F.interpolate(p,scale_factor=2,mode='bilinear',align_corners=False); hard=P.argmax(1); one=F.one_hot(hard,K).permute(0,3,1,2).float()
    pick=lambda q: (torch.rand(b,1,1,1,device='cuda')<q).float()
    # --- desenho chapado de traço grosso, com as MESMAS partes marcadas ---
    flat=pick(.35)
    if flat.any():
        area=one.sum((2,3)).clamp(min=1); mean=torch.einsum('bkhw,bchw->bkc',one,x)/area[...,None]
        new=torch.rand(b,K,3,device='cuda'); dark=torch.rand(b,K,1,device='cuda'); new=torch.where(dark<.22,new*.12,torch.where(dark>.8,1-new*.08,new))
        keep=(torch.rand(b,K,1,device='cuda')<.45).float(); col=mean*keep+new*(1-keep)
        skin=col[:,3]; ear=(torch.rand(b,1,device='cuda')<.8).float()
        for q in (6,8,13): col[:,q]=skin*ear+col[:,q]*(1-ear)
        sh=rnd(b,0,.7); base=torch.einsum('bkhw,bkc->bchw',one,col); det=x-torch.einsum('bkhw,bkc->bchw',one,mean); det=(det*6).round()/6
        y=(base+det*sh).clamp(0,1)
        e=torch.zeros(b,1,512,512,device='cuda'); e[:,:,1:]=torch.maximum(e[:,:,1:],(hard[:,None,1:]!=hard[:,None,:-1]).float()); e[:,:,:,1:]=torch.maximum(e[:,:,:,1:],(hard[:,None,:,1:]!=hard[:,None,:,:-1]).float())
        r=random.choice([3,5,7,11]); e=F.avg_pool2d(F.max_pool2d(e,r,1,r//2),3,1,1); y=y*(1-e)+rnd(b,0,.12,3,1,1)*e
        ek=pick(.4); eye=F.interpolate(p[:,4:5],scale_factor=2,mode='bilinear',align_corners=False); y=y*(1-eye*ek)+ek*eye*(eye<.93).float()*pick(.5)*.95   # olho preto chapado, às vezes com aro branco
        x=x*(1-flat)+y*flat
    # --- fundo trocado: liso, degradê ou outra ilustração ---
    m=F.avg_pool2d((P[:,:1]<.5).float(),3,1,1); g=torch.linspace(0,1,512,device='cuda')[None,None,:,None]
    c0=rnd(b,0,1,3,1,1); w=torch.rand(b,1,1,1,device='cuda'); c0=torch.where(w<.3,torch.ones_like(c0),torch.where(w>.85,c0*.05,c0)); c1=torch.where(w<.6,c0,rnd(b,0,1,3,1,1))
    solid=(c0*(1-g)+c1*g).expand_as(x); rep=pick(.5); x=x*(1-rep)+rep*(x*m+solid*(1-m))
    # --- cor ---
    j=torch.eye(3,device='cuda')[None]+torch.randn(b,3,3,device='cuda')*.10*(torch.rand(b,1,1,device='cuda')<.7); perm=torch.stack([torch.eye(3,device='cuda')[torch.randperm(3,device='cuda')] if random.random()<.15 else torch.eye(3,device='cuda') for _ in range(b)])
    x=torch.einsum('bcd,bdhw->bchw',j@perm,x); gr=x.mean(1,keepdim=True); q=pick(.12); x=gr*q+x*(1-q)
    x=((x-.5)*rnd(b,.7,1.3)+.5+rnd(b,-.15,.15)).clamp(0,1)**rnd(b,.7,1.45)
    z=random.random()
    if z<.2: x=F.interpolate(F.interpolate(x,scale_factor=random.uniform(.35,.8),mode='bilinear',antialias=True),size=(512,512),mode='bilinear')
    x=x+torch.randn_like(x)*rnd(b,0,.03)*pick(.3)
    return x.clamp(0,1),p,ins
W=torch.tensor([1,1,2,1.5,3,4,3,5,2,1,1.3,1.2,1.5,4.]).cuda()
def loss_of(l,p,ins):
    l=l.float(); p=p/p.sum(1,keepdim=True).clamp(min=1e-3); lp=l.log_softmax(1); w=(p*W[None,:,None,None]).sum(1)*ins[:,0]
    ce=-(p*lp).sum(1); q=lp.exp(); pt=(q*p).sum(1).clamp(0,1); ce=(ce*(1-.6*pt)*w).sum()/w.sum()
    i=(q*p*ins).sum((0,2,3)); d=1-(2*i+50)/((q*ins).sum((0,2,3))+(p*ins).sum((0,2,3))+50); return ce+.5*d.mean()
@torch.no_grad()
def valida(m,dl):
    I=torch.zeros(K).cuda(); U=torch.zeros(K).cuda(); m.eval()
    for x,p in dl:
        x=x.cuda().permute(0,3,1,2).float()/255; t=p.cuda().argmax(1)
        with torch.autocast('cuda',dtype=torch.bfloat16): k=m(x-.5).argmax(1)
        for c in range(K): I[c]+=((k==c)&(t==c)).sum(); U[c]+=((k==c)|(t==c)).sum()
    return (I/U.clamp(min=1)).cpu().numpy()
if __name__=='__main__':
    name=sys.argv[1]; minutes=float(sys.argv[2]); init=sys.argv[3] if len(sys.argv)>3 else None; lr0=float(sys.argv[4]) if len(sys.argv)>4 else 2e-3
    allf=[f for f in sorted(glob.glob(B+'/data/*.jpg')) if os.path.exists(f[:-4]+'.npz')]; val=[f for i,f in enumerate(allf) if int(os.path.basename(f)[3:7])%25==7]; tr=[f for f in allf if f not in set(val)]
    print('treino',len(tr),'validação',len(val),flush=True); torch.backends.cudnn.benchmark=True
    BS=12; dl=torch.utils.data.DataLoader(D(tr),BS,shuffle=True,num_workers=3,persistent_workers=True,drop_last=True,pin_memory=True); vl=torch.utils.data.DataLoader(D(val[:240]),16,num_workers=0)
    m=Parts().cuda().to(memory_format=torch.channels_last)
    if init: m.load_state_dict(torch.load(init,weights_only=True))
    ema=copy.deepcopy(m); o=torch.optim.AdamW(m.parameters(),lr=lr0,weight_decay=.02); T=minutes*60; t0=time.time(); n=0; run=0; ep=0; last=0
    while time.time()-t0<T:
        ep+=1
        for x,p in dl:
            f=(time.time()-t0)/T
            if f>=1: break
            for g in o.param_groups: g['lr']=lr0*min(1,(n+1)/400)*(.5+.5*math.cos(math.pi*f))+1e-6
            x=x.cuda(non_blocking=True).permute(0,3,1,2).float()/255; p=p.cuda(non_blocking=True).float()/255; m.train()
            x,p,ins=aug(x,p)
            with torch.autocast('cuda',dtype=torch.bfloat16): l=m((x-.5).to(memory_format=torch.channels_last))
            L=loss_of(l,p,ins); o.zero_grad(set_to_none=True); L.backward(); torch.nn.utils.clip_grad_norm_(m.parameters(),2.); o.step(); n+=1; run=.98*run+.02*L.item() if n>1 else L.item()
            k=min(.999,(1+n)/(20+n))
            with torch.no_grad():
                for a,b in zip(ema.state_dict().values(),m.state_dict().values()):
                    if a.dtype.is_floating_point: a.lerp_(b,1-k)
                    else: a.copy_(b)
            if n%100==0: print(f'{n} ep{ep} {time.time()-t0:.0f}s perda {run:.3f}',flush=True)
        if time.time()-last>600 or time.time()-t0>=T:
            last=time.time(); v=valida(ema,vl); print('IoU média',round(float(v.mean()),3),' '.join(f'{q:.2f}' for q in v),flush=True); torch.save(ema.state_dict(),f'{B}/runs/{name}.pt')
