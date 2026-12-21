# Confere os WebP gravados pelo teste WebpEncode (AUREA_WEBP_DUMP=<pasta>) com um
# decodificador independente (libwebp, pelo Pillow). Cada quadro tem o RGBA
# original ao lado: <nome>.<i>.<w>x<h>.rgba. Pixel com alfa 0 conta só pelo alfa.
# Uso: python tools/check_webp_dump.py <pasta>
import sys
from pathlib import Path
from PIL import Image, ImageSequence

folder = Path(sys.argv[1])
bad = 0
for webp in sorted(folder.glob('*.webp')):
    name = webp.stem
    refs = sorted(folder.glob(name + '.*.rgba'), key=lambda p: int(p.name.split('.')[1]))
    im = Image.open(webp)
    frames = [f.convert('RGBA').tobytes() for f in ImageSequence.Iterator(im)]
    durations = []
    anim = Image.open(webp)
    for i in range(getattr(anim, 'n_frames', 1)):
        anim.seek(i); anim.load(); durations.append(anim.info.get('duration'))
    ok = len(frames) == len(refs)
    worst = 0
    for i, ref in enumerate(refs[:len(frames)]):
        a = ref.read_bytes(); b = frames[i]
        if len(a) != len(b):
            ok = False; continue
        for p in range(0, len(a), 4):
            if a[p + 3] == 0 and b[p + 3] == 0:
                continue
            d = max(abs(a[p + k] - b[p + k]) for k in range(4))
            worst = max(worst, d)
    ok = ok and worst == 0
    bad += 0 if ok else 1
    print('%-10s %s  %d quadro(s) (esperado %d)  tamanho %s  diferenca maxima %d  duracoes %s' % (
        name, 'OK  ' if ok else 'FALHA', len(frames), len(refs), im.size, worst, durations))
sys.exit(1 if bad else 0)
