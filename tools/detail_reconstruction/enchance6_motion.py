# Replica em torch do alinhamento do motor (me_search 16x16 + me_median + dn_accum), para treinar com o mesmo tipo de entrada.
import torch, torch.nn.functional as F
LW=torch.tensor([.2126,.7152,.0722])
def luma(x): return (x*LW.to(x)[None,:,None,None]).sum(1,keepdim=True)
def _samp(b,px,py):   # b: N,1,H,W ; px,py em pixels: N,*,* 
    h,w=b.shape[-2:]; g=torch.stack([(px+.5)/w*2-1,(py+.5)/h*2-1],-1); return F.grid_sample(b,g,mode='bilinear',padding_mode='border',align_corners=False)
def field(a,b,R=20,block=16):
    """vetores atual->vizinho por bloco (N,2,fh,fw); busca cheia +-R em passo 2, refino +-1 e meio pixel, mediana 3x3"""
    N,_,H,W=a.shape; fh,fw=(H+block-1)//block,(W+block-1)//block; dev=a.device
    cy=(torch.arange(fh,device=dev)+.5)*block-.5; cx=(torch.arange(fw,device=dev)+.5)*block-.5
    o=torch.arange(-2,3,device=dev)*4.; oy,ox=torch.meshgrid(o,o,indexing='ij'); oy,ox=oy.reshape(-1),ox.reshape(-1)
    by=cy[:,None,None]+oy; bx=cx[:,None,None]+ox                      # fh,1,25 / fw,1,25
    Y=by.expand(fh,fw,25).reshape(fh,-1); X=bx.permute(1,0,2).expand(fh,fw,25).reshape(fh,-1)
    Y=Y[None].expand(N,-1,-1); X=X[None].expand(N,-1,-1); A=_samp(a,X,Y).view(N,fh,fw,25)
    def cost(v):                                                       # v: N,fh,fw,2
        q=_samp(b,X+v[...,0:1].expand(-1,-1,-1,25).reshape(N,fh,-1),Y+v[...,1:2].expand(-1,-1,-1,25).reshape(N,fh,-1)).view(N,fh,fw,25)
        return (A-q).abs().mean(-1)+.5*.01*v.norm(dim=-1)
    best=torch.zeros(N,fh,fw,2,device=dev); bc=cost(best)
    def tryall(base,offs):
        nonlocal best,bc
        for dx,dy in offs:
            v=base+torch.tensor([dx,dy],device=dev,dtype=a.dtype); c=cost(v); m=c<bc; bc=torch.where(m,c,bc); best=torch.where(m[...,None],v,best)
    tryall(torch.zeros_like(best),[(x,y) for y in range(-R,R+1,4) for x in range(-R,R+1,4)])
    for s in (2,1,.5): tryall(best.clone(),[(x*s,y*s) for y in (-1,0,1) for x in (-1,0,1) if x or y])
    v=F.pad(best.permute(0,3,1,2),(1,1,1,1),mode='replicate'); u=F.unfold(v,3).view(N,2,9,fh*fw)
    d=(u[:,:,:,None]-u[:,:,None]).abs().sum(1).sum(2); d[:,4]-=1e-4; k=d.argmin(1); return torch.gather(u,2,k[:,None,None].expand(-1,2,1,-1))[:,:,0].view(N,2,fh,fw)
def accum(acc,W,cur,nb,dist,h,block=16):
    N,_,H,Wd=cur.shape; dev=cur.device; la,lb=luma(cur),luma(nb); f=field(la,lb); fh,fw=f.shape[-2:]
    yy,xx=torch.meshgrid(torch.arange(H,device=dev,dtype=cur.dtype),torch.arange(Wd,device=dev,dtype=cur.dtype),indexing='ij')
    g=torch.stack([(xx+.5)/(block*fw)*2-1,(yy+.5)/(block*fh)*2-1],-1)[None].expand(N,-1,-1,-1)
    cands=[F.grid_sample(f,g,mode='bilinear',padding_mode='border',align_corners=False)]
    c0x=torch.floor((xx+.5)/block-.5).long(); c0y=torch.floor((yy+.5)/block-.5).long()
    for j,i in ((0,0),(0,1),(1,0),(1,1)): cands.append(f[:,:,(c0y+j).clamp(0,fh-1),(c0x+i).clamp(0,fw-1)])
    bd=torch.full((N,1,H,Wd),1e9,device=dev); bv=cands[0]
    for v in cands:
        q=_samp(lb,xx+v[:,0],yy+v[:,1]); d=F.avg_pool2d(F.pad((la-q).abs(),(1,1,1,1),mode='replicate'),3,1); m=d<bd; bd=torch.where(m,d,bd); bv=torch.where(m,v,bv)
    x=(bd-.5*h).clamp_min(0)/h; w=dist*torch.exp(-x*x); n=_samp(nb,xx+bv[:,0],yy+bv[:,1])
    return (acc*W+n*w)/(W+w),W+w
def fuse(cur,nbs,h=.035):
    """nbs: [(tensor, distancia_em_quadros)] do mais perto ao mais longe; devolve a media alinhada"""
    acc,W=cur,torch.ones_like(cur[:,:1])
    for nb,k in nbs: acc,W=accum(acc,W,cur,nb,1/(1+.3*(k-1)),h)
    return acc
