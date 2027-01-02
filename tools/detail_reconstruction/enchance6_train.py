# AureaEnchance v6: rede em meia resolucao que ve o quadro atual + a media alinhada dos vizinhos. treino.py nome camadas passos1 passosGAN [professor.pt]
import torch, torch.nn as nn, torch.nn.functional as F, numpy as np, sys, os, time, threading, queue, copy
ROOT=os.path.abspath(os.path.join(os.path.dirname(__file__),'..','..'))+'/'
sys.path.insert(0,ROOT+'tools/detail_reconstruction')
D=ROOT+'build/enchance-v6/'
class Rep(nn.Module):   # soma de ramos lineares; vira UMA 3x3 na exportacao
    def __init__(s,i,o):
        super().__init__(); s.a=nn.Conv2d(i,o,3); s.b=nn.Conv2d(i,2*o,1,bias=False); s.c=nn.Conv2d(2*o,o,3); s.r=i==o
        for m in (s.a,s.b,s.c): nn.init.kaiming_normal_(m.weight,a=.2); m.weight.data*=.5
        s.g=nn.Parameter(torch.ones(1)) if s.r else None
    def fuse(s):
        w=s.a.weight+torch.einsum('omhw,mi->oihw',s.c.weight,s.b.weight[:,:,0,0]); b=s.a.bias+s.c.bias
        if s.r: e=torch.zeros_like(w); e[range(w.shape[0]),range(w.shape[0]),1,1]=1; w=w+s.g*e
        return w,b
    def forward(s,x): w,b=s.fuse(); return F.conv2d(F.pad(x,(1,1,1,1),mode='replicate'),w,b)
class Net6(nn.Module):
    def __init__(s,n=14,c=32):
        super().__init__(); s.n=n; s.c=nn.ModuleList([Rep(24 if i==0 else c,48 if i==n-1 else c) for i in range(n)]); s.p=nn.ParameterList([nn.Parameter(torch.full((1,c,1,1),.1)) for _ in range(n-1)])
        # Camadas perto da identidade e saida em zero: sem isto o sinal morria camada a camada e a rede virava so a ampliacao bilinear (q14, 01/01).
        for i,m in enumerate(s.c):
            m.a.bias.data.zero_(); m.c.bias.data.zero_()
            if m.r: m.a.weight.data*=.1; m.b.weight.data*=.1
        for z in (s.c[-1].a,s.c[-1].c): z.weight.data.zero_()
    def forward(s,cur,acc):
        x=torch.cat([F.pixel_unshuffle(cur,2),F.pixel_unshuffle(acc,2)],1)
        for i,m in enumerate(s.c):
            x=m(x)
            if i<s.n-1: x=x.clamp_min(0)+s.p[i]*x.clamp_max(0)
        return F.interpolate(cur,scale_factor=2,mode='bilinear',align_corners=False)+F.pixel_shuffle(x,4)
def gk(s,n): x=torch.arange(n)-n//2; k=torch.exp(-x**2/(2*s*s)); k=k/k.sum(); return (k[:,None]*k[None])
def blur(x,s,n): k=gk(s,n).to(x)[None,None].expand(x.shape[1],1,n,n); return F.conv2d(F.pad(x,(n//2,)*4,mode='reflect'),k,groups=x.shape[1])
def usm(x,w=.5,s=1.6): b=blur(x,s,9); r=x-b; m=blur((r.abs()>10/255).float(),s,9); return m*(x+w*r).clamp(0,1)+(1-m)*x
class Disc(nn.Module):
    def __init__(s,f=32):
        super().__init__(); S=nn.utils.spectral_norm; c=lambda i,o,k=3,t=1:S(nn.Conv2d(i,o,k,t,1,bias=False))
        s.a=nn.Conv2d(3,f,3,1,1); s.b=c(f,2*f,4,2); s.d=c(2*f,4*f,4,2); s.e=c(4*f,4*f,4,2); s.u1=c(4*f,4*f); s.u2=c(4*f,2*f); s.u3=c(2*f,f); s.o=nn.Conv2d(f,1,3,1,1)
    def forward(s,x):
        l=lambda t:F.leaky_relu(t,.2,True); up=lambda t:F.interpolate(t,scale_factor=2,mode='bilinear',align_corners=False)
        a=l(s.a(x)); b=l(s.b(a)); d=l(s.d(b)); e=l(s.e(d)); e=l(s.u1(up(e)))+d; e=l(s.u2(up(e)))+b; e=l(s.u3(up(e)))+a; return s.o(e)
class Feat(nn.Module):  # semelhanca de textura medida dentro da rede BSD-3 ja embutida no app (nada de VGG/ImageNet)
    def __init__(s):
        super().__init__(); from esrgan_teacher import load_teacher
        s.b=load_teacher(1.).body[:34].cuda().half().eval().requires_grad_(False)
    def forward(s,x):
        o=[]; x=x.half()
        for i,m in enumerate(s.b):
            x=m(x)
            if i in (9,21,33): o.append(x.float())
        return o
class Lote:
    def __init__(s,bs,lc,cj='1'):
        s.h=np.load(D+f'dados/hr{cj}.npy',mmap_mode='r'); s.l=np.load(D+f'dados/lr{cj}.npy',mmap_mode='r'); s.q=queue.Queue(12); s.bs,s.lc=bs,lc
        for i in range(4): threading.Thread(target=s.go,args=(i,),daemon=True).start()
    def go(s,i):
        r=np.random.default_rng(int(time.time())+i*77); c=s.lc
        while True:
            H,L=[],[]
            for _ in range(s.bs):
                k=r.integers(len(s.h)); y,x=(r.integers(0,(256-c)//2+1,2)*2); h=s.h[k,2*y:2*y+2*c,2*x:2*x+2*c]; l=s.l[k][[0,r.choice(3,p=[.25,.35,.4])],y:y+c,x:x+c]
                if r.random()<.5: h=h[:,::-1]; l=l[:,:,::-1]
                if r.random()<.5: h=h.transpose(1,0,2); l=l.transpose(0,2,1,3)
                H.append(h); L.append(l)
            s.q.put((torch.from_numpy(np.stack(H).copy()),torch.from_numpy(np.stack(L).copy())))
    def __call__(s):
        h,l=s.q.get(); h=h.cuda(non_blocking=True).permute(0,3,1,2).float()/255; l=l.cuda(non_blocking=True).permute(0,1,4,2,3).float()/255; return h,l[:,0],l[:,1]
def vivo(net,c,a):   # variacao do residuo: perto de zero = a rede nao faz nada
    with torch.no_grad(): return (net(c,a)-F.interpolate(c,scale_factor=2,mode='bilinear',align_corners=False)).std(0).mean().item()
def val(net):
    h=np.load(D+'dados/hr2.npy',mmap_mode='r'); l=np.load(D+'dados/lr2.npy',mmap_mode='r'); r=[]
    with torch.inference_mode():
        for i in range(len(h)):
            H=torch.from_numpy(h[i].copy()).cuda().permute(2,0,1)[None].float()/255; L=torch.from_numpy(l[i].copy()).cuda().permute(0,3,1,2).float()/255
            p=lambda a:-10*torch.log10(((a-H)[...,8:-8,8:-8]**2).mean()).item(); r.append([p(F.interpolate(L[:1],scale_factor=2,mode='bicubic').clamp(0,1)),p(net(L[:1],L[:1]).clamp(0,1)),p(net(L[:1],L[2:3]).clamp(0,1))])
    return np.round(np.mean(r,0),3)
if __name__=='__main__':
    nome,n,p1,p2=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]),int(sys.argv[4]); ini=sys.argv[5] if len(sys.argv)>5 else None
    torch.backends.cudnn.benchmark=True; net=Net6(n).cuda(); ema=copy.deepcopy(net)
    if ini: net.load_state_dict(torch.load(ini)); ema.load_state_dict(net.state_dict())
    L=Lote(16,80); ft=Feat(); T=p1+p2; d=Disc().cuda() if p2 else None; op=torch.optim.Adam(net.parameters(),1e-3,betas=(.9,.99)); od=torch.optim.Adam(d.parameters(),2e-4,betas=(.9,.99)) if p2 else None
    sc=torch.amp.GradScaler('cuda'); t0=time.time(); M={}
    am=lambda t:torch.autocast('cuda',torch.float16)
    for it in range(T):
        g=it>=p1; lr=(1e-3*(.5+.5*np.cos(np.pi*it/max(p1,1)))+2e-5) if not g else 2e-4*(1 if it<p1+p2*.6 else .3)
        lr*=min(1,(it+1)/300)
        for q in op.param_groups: q['lr']=lr
        h,c,a=L(); u=usm(h); hl=usm(F.avg_pool2d(h,2),.35)
        o=net(c,a); l1=F.l1_loss(o,u); l2=F.l1_loss(F.avg_pool2d(o,2),hl); dx=lambda t:t[...,1:]-t[...,:-1]; dy=lambda t:t[...,1:,:]-t[...,:-1,:]
        gr=F.l1_loss(dx(o),dx(u))+F.l1_loss(dy(o),dy(u)); (yy,xx)=np.random.randint(0,65,2); k=(...,slice(yy,yy+96),slice(xx,xx+96)); fo,fh=ft(o[k]),[z.detach() for z in ft(u[k])]; fl=sum(F.l1_loss(x,y)/(y.abs().mean()+1e-3) for x,y in zip(fo,fh))/3
        ls=l1+l2+.5*gr+(.03 if not g else .06)*fl
        if g:
            for q in d.parameters(): q.requires_grad_(False)
            q=np.random.randint(0,33,2); z=(...,slice(q[0],q[0]+128),slice(q[1],q[1]+128))
            with am(0): lg=d(o[z])
            lg=lg.float(); ls=ls+.012*F.binary_cross_entropy_with_logits(lg,torch.ones_like(lg))
        op.zero_grad(); ls.backward(); nn.utils.clip_grad_norm_(net.parameters(),.5); op.step()
        if g:
            for q in d.parameters(): q.requires_grad_(True)
            with am(0): dr,df=d(u[z]),d(o.detach()[z])
            dr,df=dr.float(),df.float(); dl=F.binary_cross_entropy_with_logits(dr,torch.ones_like(dr))+F.binary_cross_entropy_with_logits(df,torch.zeros_like(df)); od.zero_grad(); sc.scale(dl).backward(); sc.step(od); sc.update(); M['d']=dl.item()
        with torch.no_grad():
            b=.999 if it>2000 else .9
            for x,y in zip(ema.parameters(),net.parameters()): x.lerp_(y,1-b)
        if it in (50,100,150,200,250) or it%1000==0 or it==T-1: print(it,round(time.time()-t0),f'l1 {l1.item():.4f} f {fl.item():.3f}',M,'val bic/1q/5q',val(ema),f'res {vivo(ema,c,a):.4f}',flush=True); torch.save(ema.state_dict(),D+f'redes/{nome}.pt')
        if it%1000==0 and it and vivo(ema,c,a)<.004: raise SystemExit('REDE MORTA')
        if it==p1-1: torch.save(ema.state_dict(),D+f'redes/{nome}-l1.pt')
        while it%50==0 and os.path.exists(D+'../ui20/medindo.flag'): time.sleep(3)
