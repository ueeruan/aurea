"""Miniaturas prontas dos efeitos do app (engine/assets/effect_previews).

O navegador de efeitos compilava o shader de cada efeito só para desenhar o
cartão; em muitos aparelhos isso esgotava a memória e derrubava o app. As
miniaturas saem daqui, do MESMO motor, e vão no pacote (Android e iOS).

Uso: python tools/bake_effect_previews.py <pasta com os PNG>
A pasta vem do teste Gpu/EffectPreviewAuditOnThePhoto com
AUREA_PREVIEW_AUDIT=android/app/src/main/assets/previa_efeitos.jpg e
AUREA_PREVIEW_DUMP=<pasta> (um <chave do efeito>.png de 256x256 por efeito).
"""
import pathlib
import sys

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "engine/assets/effect_previews/effect-previews"


def type_id(key: str) -> int:
    """effect_type_id (Effect.hpp): FNV-1a de 32 bits da chave."""
    h = 2166136261
    for b in key.encode():
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def main() -> None:
    source = pathlib.Path(sys.argv[1])
    files = sorted(source.glob("*.png"))
    if not files:
        sys.exit("nenhuma miniatura em " + str(source))
    OUT.mkdir(parents=True, exist_ok=True)
    for old in OUT.glob("*.webp"):
        old.unlink()
    total = 0
    for f in files:
        dest = OUT / f"{type_id(f.stem)}.webp"
        if dest.exists():
            sys.exit(f"id repetido: {f.stem}")
        Image.open(f).convert("RGBA").save(dest, "WEBP", quality=84, method=6)
        total += dest.stat().st_size
    print(f"{len(files)} miniaturas, {total / 1e6:.2f} MB em {OUT}")


if __name__ == "__main__":
    main()
