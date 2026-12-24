# exporta.py <pesos.pt> <saida sem extensão>: AureaParts → ncnn (.param/.bin fp16), BatchNorm fundida na convolução
import sys,struct,torch,numpy as np,os
sys.path.insert(0,os.path.dirname(__file__)); from rede import Parts,K
class W:
    def __init__(s): s.l=[]; s.b=bytearray(); s.n=0; s.blobs=set()
    def blob(s): s.n+=1; return f'b{s.n}'
    def lay(s,t,i,o,p=''): s.l.append(f'{t:<24} {t.lower()}{len(s.l)} {len(i)} {len(o)} {" ".join(list(i)+list(o))} {p}'.rstrip()); s.blobs.update(i); s.blobs.update(o)
    def op(s,t,i,p=''): o=s.blob(); s.lay(t,i,[o],p); return o
    def split(s,x,n=2): o=[s.blob() for _ in range(n)]; s.lay('Split',[x],o); return o
    def conv(s,x,w,b,st=1,g=1,relu=False):
        o,k=w.shape[0],w.shape[2]; h=w.detach().cpu().numpy().astype(np.float16).tobytes(); h+=b'\0'*(-len(h)%4)
        s.b+=struct.pack('<I',0x01306B47)+h+b.detach().cpu().numpy().astype(np.float32).tobytes()
        p=f'0={o} 1={k} 3={st} 4={k//2} 5=1 6={w.numel()}'+(f' 7={g}' if g>1 else '')+(' 9=1' if relu else '')
        return s.op('ConvolutionDepthWise' if g>1 else 'Convolution',[x],p)
    def C(s,x,m):
        c,b=m.c,m.b; k=b.weight/(b.running_var+b.eps).sqrt(); return s.conv(x,c.weight*k[:,None,None,None],b.bias-b.running_mean*k,c.stride[0],c.groups,m.a)
    def IR(s,x,m):
        if m.r: a,x=s.split(x)
        y=s.C(s.C(s.C(x,m.x),m.d),m.p); return s.op('BinaryOp',[a,y],'0=0') if m.r else y
def export(m,out):
    m=m.float().cpu().eval(); w=W(); w.lay('Input',[],['in0'],'0=512 1=512 2=3'); x=w.C(w.C('in0',m.s0[0]),m.s0[1]); f=[x]
    skips=[]
    for st in m.st:
        a,x=w.split(f[-1]); skips.append(a)
        for q in st: x=w.IR(x,q)
        f.append(x)
    a,b=w.split(f[4]); c=f'2={m.cx.g.weight.shape[0]}'; g=w.op('Pooling',[a],'0=1 4=1'); g=w.op('Reshape',[g],'0=1 1=1 '+c); g=w.conv(g,m.cx.g.weight,m.cx.g.bias,relu=True); g=w.op('Reshape',[g],'0=1 1=1 '+c)
    y=w.C(w.op('BinaryOp',[b,g],'0=0'),m.cx.p)
    for u,l in zip(m.u,(skips[3],skips[2],skips[1],skips[0])):
        t=w.op('Interp',[w.C(y,u.i)],'0=2 1=2.0 2=2.0'); t=w.op('BinaryOp',[t,w.C(l,u.l)],'0=0'); a,t=w.split(t); y=w.op('BinaryOp',[a,w.C(w.C(w.C(w.C(t,u.a),u.b),u.c),u.d)],'0=0')
    w.conv(y,m.o.weight,m.o.bias); w.l[-1]=w.l[-1].replace(f'b{w.n} ','out0 '); w.blobs.discard(f'b{w.n}'); w.blobs.add('out0')
    open(out+'.param','w',newline='\n').write('7767517\n%d %d\n'%(len(w.l),len(w.blobs))+'\n'.join(w.l)+'\n'); open(out+'.bin','wb').write(w.b); print(len(w.l),'camadas',len(w.b)/1e6,'MB')
if __name__=='__main__':
    m=Parts(); 
    if sys.argv[1]!='-': m.load_state_dict(torch.load(sys.argv[1],map_location='cpu',weights_only=True))
    else:
        torch.manual_seed(1); m.train(); m(torch.rand(2,3,512,512)-.5)      # pesos ao acaso, só para provar a conversão
    m.eval(); export(m,sys.argv[2]); torch.manual_seed(3); x=torch.rand(1,3,64,64); x=torch.nn.functional.interpolate(x,size=(512,512),mode='bilinear')-.5
    with torch.no_grad(): y=m(x)
    x.numpy().astype(np.float32).tofile(sys.argv[2]+'.in'); y.numpy().astype(np.float32).tofile(sys.argv[2]+'.ref')
