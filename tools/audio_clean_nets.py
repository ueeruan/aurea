"""Converte as redes do "Limpar som" para o formato próprio do motor (.anet).

    python -I tools/audio_clean_nets.py ruido  <pasta com enc/erb_dec/df_dec.onnx>  engine/assets/audio/ruido-voz.anet
    python -I tools/audio_clean_nets.py divisao <prefixo do checkpoint 2stems>       engine/assets/audio/divisao-voz.anet

Os arquivos de origem são lidos como dados (protobuf e tabela do TensorFlow): nada
deles é executado e nenhuma biblioteca de rede é necessária, só o numpy.
Procedência, licenças e hashes: engine/assets/audio/README.md.

Formato .anet (little-endian): "AURANET1", u32 quantos; depois cada tensor:
u32 tipo (1 = meia precisão, 2 = 8 bits com uma escala f32 por linha), u32 dims[4];
os dados, completados até múltiplo de 4 bytes. A ordem é a que o C++ lê.
"""
import struct
import sys

import numpy as np


# --- leitura dos arquivos de origem ---------------------------------------------
def vi(b,i):
    r=s=0
    while 1:
        c=b[i]; i+=1; r|=(c&127)<<s; s+=7
        if c<128: return r,i
def msg(b):
    i=0; o={}
    while i<len(b):
        k,i=vi(b,i); f,w=k>>3,k&7
        if w==0: v,i=vi(b,i)
        elif w==1: v=b[i:i+8]; i+=8
        elif w==2: n,i=vi(b,i); v=b[i:i+n]; i+=n
        elif w==5: v=b[i:i+4]; i+=4
        else: raise ValueError(w)
        o.setdefault(f,[]).append(v)
    return o
def sg(v): return v-(1<<64) if v>>63 else v
def ints(l):
    r=[]
    for v in l:
        if isinstance(v,int): r.append(sg(v))
        else:
            i=0
            while i<len(v): x,i=vi(v,i); r.append(sg(x))
    return r
def tensor(t):
    m=msg(t); d=ints(m.get(1,[])); ty=m[2][0]; n=m.get(8,[b''])[0].decode(); dt={1:'<f4',7:'<i8',6:'<i4',9:'?',11:'<f8',10:'<f2'}[ty]
    if 9 in m: a=np.frombuffer(bytes(m[9][0]),dt)
    elif ty==1: a=np.frombuffer(b''.join(bytes(x) for x in m.get(4,[])),'<f4')
    elif ty==7: a=np.array(ints(m.get(7,[])))
    else: a=np.array(ints(m.get(5,[])))
    return n,a.reshape(d)
def attr(a):
    m=msg(a); n=m[1][0].decode()
    if 20 in m and m[20][0]==1 or 2 in m: v=struct.unpack('<f',m[2][0])[0]
    elif 8 in m: v=ints(m[8])
    elif 3 in m: v=sg(m[3][0])
    elif 4 in m: v=m[4][0].decode('latin1')
    elif 5 in m: v=tensor(m[5][0])[1]
    elif 7 in m: v=[struct.unpack('<f',x)[0] if len(x)==4 else np.frombuffer(x,'<f4') for x in m[7]]
    else: v=None
    return n,v
def onnx(p):
    g=msg(msg(memoryview(open(p,'rb').read()).tobytes())[7][0]); w=dict(tensor(t) for t in g.get(5,[])); ns=[]
    for n in g[1]:
        m=msg(n); ns.append((m[4][0].decode(),[x.decode() for x in m.get(1,[])],[x.decode() for x in m.get(2,[])],dict(attr(a) for a in m.get(5,[]))))
    nm=lambda k:[msg(x)[1][0].decode() for x in g.get(k,[])]
    return ns,w,nm(11),nm(12)
def tfbundle(prefix):
    b=open(prefix+'.index','rb').read(); foot=b[-48:]; i=0; _,i=vi(foot,0); _,i=vi(foot,i); io,i=vi(foot,i); isz,i=vi(foot,i)
    def block(o,n):
        assert b[o+n]==0,'comprimido'; d=b[o:o+n]; nr=struct.unpack('<I',d[-4:])[0]; end=len(d)-4-4*nr; i=0; k=b''; r=[]
        while i<end: s,i=vi(d,i); u,i=vi(d,i); l,i=vi(d,i); k=k[:s]+d[i:i+u]; i+=u; r.append((k,d[i:i+l])); i+=l
        return r
    out={}; data=np.memmap(prefix+'.data-00000-of-00001',mode='r')
    for _,h in block(io,isz):
        o,i=vi(h,0); n,i=vi(h,i)
        for k,v in block(o,n):
            if not k: continue
            m=msg(v); sh=[ints(msg(x).get(1,[0]))[0] for x in msg(m[2][0]).get(2,[])] if 2 in m else []; off=m.get(4,[0])[0]; sz=m[5][0]; dt={1:'<f4',9:'<i8',3:'<i4'}[m[1][0]]
            out[k.decode()]=np.frombuffer(data[off:off+sz].tobytes(),dt).reshape(sh)
    return out


# --- escrita ----------------------------------------------------------------------
class Saida:
    def __init__(self): self.t = []
    def meia(self, a):
        a = np.asarray(a, 'f4'); assert np.isfinite(a).all() and np.abs(a).max(initial=0) < 65000
        self.t.append((1, a.shape, a.astype('<f2').tobytes()))
    def oito(self, a):
        a = np.asarray(a, 'f4'); r = a.reshape(a.shape[0], -1); e = np.maximum(np.abs(r).max(1), 1e-12) / 127
        self.t.append((2, a.shape, e.astype('<f4').tobytes() + np.clip(np.round(r / e[:, None]), -127, 127).astype('i1').tobytes()))
    def grava(self, caminho):
        with open(caminho, 'wb') as f:
            f.write(b'AURANET1' + struct.pack('<I', len(self.t)))
            for tipo, forma, d in self.t:
                f.write(struct.pack('<5I', tipo, *(list(forma) + [1] * (4 - len(forma)))) + d + b'\0' * (-len(d) % 4))
            print(caminho, f.tell(), 'bytes', len(self.t), 'tensores')


def ruido(pasta, saida):
    """DeepFilterNet3: os pesos na ordem em que cada grafo os usa."""
    s = Saida()
    for nome in ('enc', 'erb_dec', 'df_dec'):
        nos, w, _, _ = onnx(f'{pasta}/{nome}.onnx')
        for op, ent, sai, at in nos:
            if op == 'Constant': w[sai[0]] = at['value']
        ops = 0
        for op, ent, sai, at in nos:
            p = [w[e] for e in ent if e in w and w[e].dtype.kind == 'f' and w[e].size]
            if op in ('Conv', 'ConvTranspose'):
                s.meia(p[0])
                if len(p) > 1: s.meia(p[1])
            elif op == 'Einsum': s.meia(p[0])
            elif op == 'GRU':
                W, R, B = p[0][0], p[1][0], p[2][0]; h = R.shape[1]
                s.meia(W.T); s.meia(R.T); s.meia(B[:3 * h]); s.meia(B[3 * h:])      # coluna por entrada
            elif op == 'MatMul': s.meia(p[0][:, 0])
            elif op == 'Add' and len(p) == 1 and p[0].shape == (1,): s.meia(p[0])
            else: continue
            ops += 1
        print(nome, ops, 'camadas')
    s.grava(saida)


def divisao(prefixo, saida):
    """Spleeter 2stems, só a rede da voz: a máscara dela basta (o resto é o instrumental)."""
    t = tfbundle(prefixo); s = Saida(); nm = lambda b, i: b + (f'_{i}' if i else '')
    def norma(i):
        n = nm('batch_normalization', i); g = t[n + '/gamma'] / np.sqrt(t[n + '/moving_variance'] + 1e-3)
        s.meia(g); s.meia(t[n + '/beta'] - t[n + '/moving_mean'] * g)
    for i in range(6):
        s.oito(t[nm('conv2d', i) + '/kernel'].transpose(3, 2, 0, 1)); s.meia(t[nm('conv2d', i) + '/bias'])
        if i < 5: norma(i)
    for i in range(6):
        s.oito(t[nm('conv2d_transpose', i) + '/kernel'].transpose(2, 3, 0, 1)); s.meia(t[nm('conv2d_transpose', i) + '/bias']); norma(6 + i)
    s.oito(t['conv2d_6/kernel'].transpose(3, 2, 0, 1)); s.meia(t['conv2d_6/bias'])
    s.grava(saida)


if __name__ == '__main__':
    {'ruido': ruido, 'divisao': divisao}[sys.argv[1]](sys.argv[2], sys.argv[3])
