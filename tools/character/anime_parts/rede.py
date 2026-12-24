# rede.py: AureaParts, a rede própria que diz a que parte do personagem cada pixel pertence (512×512 → 14×256×256)
import torch,torch.nn as nn,torch.nn.functional as F
K=14
class C(nn.Module):
    def __init__(s,i,o,k=3,st=1,g=1,act=True):
        super().__init__(); s.c=nn.Conv2d(i,o,k,st,k//2,groups=g,bias=False); s.b=nn.BatchNorm2d(o); s.a=act
    def forward(s,x): x=s.b(s.c(x)); return F.relu(x) if s.a else x
class IR(nn.Module):
    def __init__(s,i,o,st=1,k=5,e=4):
        super().__init__(); m=i*e; s.x=C(i,m,1); s.d=C(m,m,k,st,m); s.p=C(m,o,1,act=False); s.r=st==1 and i==o
    def forward(s,x): y=s.p(s.d(s.x(x))); return x+y if s.r else y
class Ctx(nn.Module):       # contexto da imagem inteira
    def __init__(s,c): super().__init__(); s.g=nn.Conv2d(c,c,1); s.p=C(c,c,1)
    def forward(s,x): return s.p(x+F.relu(s.g(x.mean((2,3),keepdim=True))))
class Up(nn.Module):
    def __init__(s,i,l,o): super().__init__(); s.l=C(l,o,1); s.i=C(i,o,1); s.a=C(o,o,5,1,o); s.b=C(o,o,1); s.c=C(o,o,3,1,o); s.d=C(o,o,1)
    def forward(s,x,l): x=F.interpolate(s.i(x),scale_factor=2,mode='bilinear',align_corners=False)+s.l(l); return x+s.d(s.c(s.b(s.a(x))))
class Parts(nn.Module):
    def __init__(s,w=(24,48,88,144,224),n=(2,3,6,5)):
        super().__init__(); s.s0=nn.Sequential(C(3,w[0],3,2),C(w[0],w[0],3))
        s.st=nn.ModuleList(nn.Sequential(IR(w[i],w[i+1],2),*[IR(w[i+1],w[i+1]) for _ in range(n[i]-1)]) for i in range(4))
        s.cx=Ctx(w[4]); s.u=nn.ModuleList([Up(w[4],w[3],128),Up(128,w[2],96),Up(96,w[1],64),Up(64,w[0],48)]); s.o=nn.Conv2d(48,K,1)
    def forward(s,x):
        f=[s.s0(x)]
        for m in s.st: f.append(m(f[-1]))
        y=s.cx(f[4])
        for u,l in zip(s.u,(f[3],f[2],f[1],f[0])): y=u(y,l)
        return s.o(y)
if __name__=='__main__':
    m=Parts(); print(sum(p.numel() for p in m.parameters())/1e6,'M',m(torch.zeros(1,3,512,512)).shape)
    n=0
    def h(mod,i,o):
        global n; n+=mod.weight.numel()*o.shape[2]*o.shape[3]
    for q in m.modules():
        if isinstance(q,nn.Conv2d): q.register_forward_hook(h)
    m(torch.zeros(1,3,512,512)); print(n/1e9,'GMAC')
