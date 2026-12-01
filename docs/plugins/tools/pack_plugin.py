#!/usr/bin/env python3
"""Confere uma pasta de plugin do AUREA e empacota em .aureaplugin.

Formatos 1 (efeitos), 2 (painéis, script e permissões), 3 (curvas, áudio DSP,
scripts por quadro e interface em árvore), 3.1 (profundidade de cena) e 3.2
(simulação na GPU).

Uso:
    python pack_plugin.py <pasta-do-plugin> [-o saida.aureaplugin]
    python pack_plugin.py --check <pasta-do-plugin>      (só confere)

O pacote é um ZIP (deflate) com o plugin.json na raiz e os arquivos que ele
cita. A conferência repete as regras que o app aplica na instalação (formato,
id, versão, parâmetros, passes, pilha, limites de tamanho) para que o erro
apareça no computador, não no aparelho. A compilação do GLSL e o quadro de
teste de 256x256 só o app faz (docs/plugins/README.md, "Limites").

Só usa a biblioteca padrão do Python 3.8+.
"""
import argparse
import json
import re
import sys
import zipfile
from pathlib import Path

# 0.4.6 ("plugin sem limites"): os mesmos tetos de engine/include/aurea/plugins/Plugin.hpp.
MAX_PARAMS = 1024         # "stack" e "audio"
MAX_SHADER_PARAMS = 252  # "shader": o bloco de uniformes de 4 KB
MAX_SHADER3D_PARAMS = 189
MAX_PASSES = 32
MAX_INPUTS = 11          # entradas + texturas do pacote, por passe
MAX_TEXTURES = 8
MAX_TEXTURE_BYTES = 64 * 1024 * 1024
MAX_LAYER_PARAMS = 8
MAX_STACK = 64
MAX_SHADER_BYTES = 1024 * 1024
MAX_MANIFEST_BYTES = 4 * 1024 * 1024
MAX_PACKAGE_BYTES = 512 * 1024 * 1024
MAX_MARGIN = 4096
SHADER_KINDS = ("shader", "shader3d", "compute")
MAX_COMPUTE_BUFFERS = 8
MAX_COMPUTE_PASSES = 4
MAX_COMPUTE_ELEMENTS = (4 * 1024 * 1024) // 16
MAX_COMPUTE_INVOCATIONS = 2 * 1024 * 1024
MAX_SIMULATION_SHADER_BYTES = 128 * 1024
PARAM_TYPES = {"float", "int", "bool", "enum", "color", "point", "angle", "layer", "curve", "gradient", "layerImage"}
CURVE_SLOTS = 16
GRADIENT_SLOTS = 32
ID_RE = re.compile(r"^[a-z0-9._-]{3,64}$")
VERSION_RE = re.compile(r"^\d{1,5}\.\d{1,5}\.\d{1,5}$")
IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,31}$")
RESERVED_PREFIXES = ("gl_", "aurea", "Aurea", "AUREA", "isf_", "IMG_", "vv_")
# Os mesmos nomes que o app recusa como id de parâmetro/entrada (PluginManifest.cpp).
RESERVED = set("""
attribute const uniform varying buffer shared coherent volatile restrict readonly writeonly atomic_uint layout
centroid flat smooth noperspective patch sample break continue do for while switch case default if else
subroutine in out inout float double int void bool true false invariant precise discard return lowp mediump
highp precision struct uint vec2 vec3 vec4 ivec2 ivec3 ivec4 uvec2 uvec3 uvec4 bvec2 bvec3 bvec4 dvec2 dvec3
dvec4 mat2 mat3 mat4 mat2x2 mat2x3 mat2x4 mat3x2 mat3x3 mat3x4 mat4x2 mat4x3 mat4x4 sampler2D sampler3D
samplerCube sampler2DShadow texture texture2D textureLod textureSize texelFetch textureGrad textureOffset
radians degrees sin cos tan asin acos atan sinh cosh tanh asinh acosh atanh pow exp log exp2 log2 sqrt
inversesqrt abs sign floor trunc round roundEven ceil fract mod modf min max clamp mix step smoothstep isnan
isinf length distance dot cross normalize faceforward reflect refract matrixCompMult outerProduct transpose
determinant inverse lessThan lessThanEqual greaterThan greaterThanEqual equal notEqual any all not dFdx dFdy
fwidth fma main uv v_uv o_color source time RENDERSIZE TIME TIMEDELTA FRAMEINDEX DATE PASSINDEX
floatBitsToInt floatBitsToUint intBitsToFloat uintBitsToFloat packUnorm2x16 unpackUnorm2x16 bitfieldExtract
bitCount findLSB findMSB frexp ldexp
""".split())
UNSTACKABLE_PREFIXES = ("aurea.time.", "aurea.audio.", "aurea.control.", "aurea.3d.", "aurea.layout.",
                        "aurea.text", "aurea.shape3d.", "plugin.")
UNSTACKABLE = {"aurea.distort.mesh_warp", "aurea.distort.puppet", "aurea.transform.parenting_helper",
               "aurea.generate.particular", "aurea.key.rotobrush"}


class Invalid(Exception):
    pass


def valid_ident(name):
    return (bool(IDENT_RE.match(name)) and "__" not in name and not name.startswith(RESERVED_PREFIXES)
            and name not in RESERVED)


def check_text(value, field, required=True):
    if value is None:
        if required:
            raise Invalid(f'falta "{field}"')
        return
    if isinstance(value, str):
        if required and not value:
            raise Invalid(f'"{field}" vazio')
        return
    if isinstance(value, dict) and value and all(isinstance(v, str) for v in value.values()):
        return
    raise Invalid(f'"{field}" deve ser texto ou um objeto idioma -> texto')


def check_param(p, index, audio=False):
    if not isinstance(p, dict):
        raise Invalid(f"parametro {index + 1} deve ser um objeto")
    pid = p.get("id")
    if not isinstance(pid, str) or not (IDENT_RE.fullmatch(pid) if audio else valid_ident(pid)):
        if audio:
            raise Invalid(f'parametro DSP {index + 1}: id invalido "{pid}" (letras, digitos e _, ate 32)')
        raise Invalid(f'parametro {index + 1}: id invalido "{pid}" (letras, digitos e _, ate 32, '
                      "sem palavra reservada do GLSL nem prefixo aurea/gl_)")
    kind = p.get("type")
    if kind not in PARAM_TYPES:
        raise Invalid(f'parametro "{pid}": tipo desconhecido "{kind}" (use {", ".join(sorted(PARAM_TYPES))})')
    if audio and kind not in ("float", "int", "bool", "enum", "angle"):
        raise Invalid(f'parametro DSP "{pid}": use float, int, bool, enum ou angle')
    check_text(p.get("label"), "label", required=False)
    if kind in ("curve", "gradient", "layerImage"):
        return pid
    if kind == "layer":
        # 0.3.1: camada ligada (só "shader3d"); "accept" filtra o tipo.
        for a in p.get("accept", []):
            if a not in ("camera", "null", "light", "any"):
                raise Invalid(f'parametro "{pid}": "accept" desconhecido "{a}" (camera, null, light ou any)')
        return pid
    if kind == "enum":
        options = p.get("options")
        if not isinstance(options, list) or not options or len(options) > 256:
            raise Invalid(f'parametro "{pid}": enum precisa de "options" (1 a 256)')
        default = p.get("default", 0)
        if not isinstance(default, (int, float)) or not 0 <= default < len(options):
            raise Invalid(f'parametro "{pid}": "default" fora das opcoes')
    elif kind == "color":
        default = p.get("default")
        if default is not None:
            ok = (isinstance(default, str) and re.match(r"^#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$", default)) or (
                isinstance(default, list) and len(default) in (3, 4) and all(isinstance(c, (int, float)) for c in default))
            if not ok:
                raise Invalid(f'parametro "{pid}": cor "default" deve ser "#RRGGBB", "#RRGGBBAA" ou [r, g, b(, a)]')
    elif kind == "point":
        default = p.get("default")
        if default is not None and not (isinstance(default, list) and len(default) == 2):
            raise Invalid(f'parametro "{pid}": ponto "default" deve ser [x, y]')
    elif kind in ("float", "int", "angle"):
        lo = p.get("min", -360 if kind == "angle" else 0)
        hi = p.get("max", 360 if kind == "angle" else (100 if kind == "int" else 1))
        if not (isinstance(lo, (int, float)) and isinstance(hi, (int, float)) and hi > lo):
            raise Invalid(f'parametro "{pid}": "max" deve ser maior que "min"')
        default = p.get("default", 0 if kind == "angle" else lo)
        if not isinstance(default, (int, float)) or not lo <= default <= hi:
            raise Invalid(f'parametro "{pid}": "default" fora de [min, max]')
    return pid


# --- 0.3.4 plugins: formato 2 (interface, script, permissoes) -------------------
ICONS = set("""wand sparkles text star bolt cloud music photo film layers gear brush clock list cube lightbulb
wrench book flag grid camera chart sliders eye folder link speed waveform""".split())
CONTROL_TYPES = {"button", "slider", "ruler", "color", "choice", "text", "list", "image", "label", "toggle",
                 "row", "column", "section", "tabs"}
CONTAINER_TYPES = {"row", "column", "section", "tabs"}
MAX_CONTROL_DEPTH = 6
REPLACEABLE_PANELS = {"transform", "effects", "blend", "presets", "material"}
FUNC_RE = re.compile(r"^[A-Za-z_$][A-Za-z0-9_$]{0,63}$")
UI_ID_RE = re.compile(r"^[A-Za-z0-9_.-]{1,32}$")
DOMAIN_RE = re.compile(r"^[a-z0-9-]+(\.[a-z0-9-]+)+$")


def safe_file(name):
    return isinstance(name, str) and bool(name) and not name.startswith(("/", "\\")) and ":" not in name \
        and not any(part in ("", ".", "..") for part in re.split(r"[/\\]", name))


def check_v2(m, folder, fmt):
    """Confere "script", "permissions", "strings" e "ui" (o mesmo que o app recusa)."""
    v2 = [k for k in ("ui", "script", "permissions", "strings") if k in m]
    if fmt == 1:
        if v2:
            raise Invalid(f'"{v2[0]}" pede "aureaPlugin": 2')
        return []
    files = []
    script = m.get("script")
    if script is not None:
        if not safe_file(script) or not script.lower().endswith(".js"):
            raise Invalid('"script" deve ser um arquivo .js do pacote (ex.: "main.js")')
        path = folder / script
        if not path.is_file():
            raise Invalid(f"arquivo de script ausente: {script}")
        if path.stat().st_size > 8 * 1024 * 1024:
            raise Invalid(f"{script} maior que 8 MB")
        files.append(script)
    perms = m.get("permissions", {})
    if not isinstance(perms, dict):
        raise Invalid('"permissions" deve ser um objeto')
    for k in perms:
        if k not in ("network", "clipboard", "files"):
            raise Invalid(f'"permissions": campo desconhecido "{k}"')
    net = perms.get("network", [])
    if not isinstance(net, list) or len(net) > 64:
        raise Invalid('"permissions".network deve ser a lista de dominios (ate 64)')
    for d in net:
        if not isinstance(d, str) or "*" in d:
            raise Invalid('"permissions".network: liste cada dominio; "*" nao e aceito')
        if "/" in d or ":" in d or not DOMAIN_RE.match(d.lower()):
            raise Invalid(f'"permissions".network: "{d}" deve ser so o dominio (sem https://, porta ou caminho)')
    functions = []
    ui = m.get("ui", {})
    if not isinstance(ui, dict):
        raise Invalid('"ui" deve ser um objeto com "panels" e/ou "actions"')
    controls = set()
    panels = ui.get("panels", [])
    if not isinstance(panels, list) or len(panels) > 32:
        raise Invalid('"ui".panels deve ser uma lista (ate 32)')
    panel_ids = {}
    for p in panels:
        pid = p.get("id") if isinstance(p, dict) else None
        if not isinstance(pid, str) or not UI_ID_RE.match(pid) or pid in panel_ids:
            raise Invalid(f'painel com "id" invalido ou repetido: {pid}')
        check_text(p.get("title"), f"{pid}.title")
        if p.get("icon", "wand") not in ICONS:
            raise Invalid(f'painel "{pid}": icone desconhecido (use {", ".join(sorted(ICONS))})')
        place = p.get("placement", "editor.panel")
        place = [place] if isinstance(place, str) else place
        allowed = ("editor.panel", "home.tab") + (("editor.fullscreen", "scene.panel") if fmt >= 3 else ())
        if not place or any(x not in allowed for x in place):
            raise Invalid(f'painel "{pid}": "placement" deve ser {", ".join(allowed)}')
        panel_ids[pid] = place
        if "replaces" in p:
            if fmt < 3:
                raise Invalid(f'painel "{pid}": "replaces" pede "aureaPlugin": 3')
            if p["replaces"] not in REPLACEABLE_PANELS or "editor.panel" not in place:
                raise Invalid(f'painel "{pid}": "replaces" aceita {", ".join(sorted(REPLACEABLE_PANELS))} em "editor.panel"')
        if p.get("onOpen"):
            functions.append(p["onOpen"])
        ctrls = p.get("controls")
        if not isinstance(ctrls, list) or not ctrls or len(ctrls) > 256:
            raise Invalid(f'painel "{pid}": precisa de "controls" (1 a 256)')
        def visit(items, depth):
            for c in items:
                cid = c.get("id") if isinstance(c, dict) else None
                if not isinstance(cid, str) or not UI_ID_RE.match(cid) or cid in controls:
                    raise Invalid(f'controle com "id" invalido ou repetido: {cid}')
                controls.add(cid)
                ctype = c.get("type")
                if ctype not in CONTROL_TYPES:
                    raise Invalid(f'controle "{cid}": tipo desconhecido "{ctype}"')
                for ev in ("onClick", "onChange", "onSelect"):
                    fn = c.get(ev)
                    if fn is not None:
                        if not isinstance(fn, str) or not FUNC_RE.match(fn):
                            raise Invalid(f'controle "{cid}": "{ev}" deve ser o nome de uma funcao')
                        functions.append(fn)
                if ctype == "button" and not c.get("onClick"):
                    raise Invalid(f'controle "{cid}": botao precisa de "onClick"')
                if ctype == "choice" and not c.get("options"):
                    raise Invalid(f'controle "{cid}": "choice" precisa de "options"')
                if ctype == "image" and c.get("src") is not None:
                    src = c["src"]
                    if not safe_file(src) or not src.lower().endswith((".png", ".jpg", ".jpeg")) or not (folder / src).is_file():
                        raise Invalid(f'controle "{cid}": imagem ausente ou invalida: {src}')
                if ctype in CONTAINER_TYPES:
                    if fmt < 3:
                        raise Invalid(f'controle "{cid}": "{ctype}" pede "aureaPlugin": 3')
                    if depth >= MAX_CONTROL_DEPTH:
                        raise Invalid(f'controle "{cid}": interface com mais de {MAX_CONTROL_DEPTH} niveis')
                    children = c.get("children")
                    if not isinstance(children, list) or not children:
                        raise Invalid(f'controle "{cid}": precisa de "children"')
                    if ctype == "tabs" and any(not isinstance(x, dict) or x.get("type") != "section" for x in children):
                        raise Invalid(f'controle "{cid}": "tabs" so aceita "section"')
                    visit(children, depth + 1)
        visit(ctrls, 1)
    actions = ui.get("actions", [])
    if not isinstance(actions, list) or len(actions) > 128:
        raise Invalid('"ui".actions deve ser uma lista (ate 128)')
    for a in actions:
        aid = a.get("id") if isinstance(a, dict) else None
        if not isinstance(aid, str) or not UI_ID_RE.match(aid):
            raise Invalid(f'acao com "id" invalido: {aid}')
        check_text(a.get("title"), f"{aid}.title")
        place = a.get("placement")
        allowed = ("editor.menu", "layer.menu", "layer.toolbar") + (("add.menu", "scene.menu") if fmt >= 3 else ())
        if place not in allowed:
            raise Invalid(f'acao "{aid}": "placement" deve ser {", ".join(allowed)}')
        if place == "layer.toolbar" and "icon" not in a:
            raise Invalid(f'acao "{aid}": botao da barra da camada precisa de "icon"')
        if a.get("icon", "wand") not in ICONS:
            raise Invalid(f'acao "{aid}": icone desconhecido')
        if bool(a.get("call")) == bool(a.get("panel")):
            raise Invalid(f'acao "{aid}": use "call" (funcao) ou "panel" (painel), um dos dois')
        if a.get("call"):
            functions.append(a["call"])
        else:
            target_places = {"scene.panel"} if place == "scene.menu" else {"editor.panel", "editor.fullscreen"}
            if not target_places & set(panel_ids.get(a["panel"], [])):
                expected = " ou ".join(sorted(target_places))
                raise Invalid(f'acao "{aid}": o painel "{a["panel"]}" nao existe ou precisa de {expected}')
    if functions and not script:
        raise Invalid(f'a interface chama "{functions[0]}", mas o plugin nao tem "script"')
    if script:
        text = (folder / script).read_text(encoding="utf-8", errors="replace")
        for fn in sorted(set(functions)):
            if not re.search(r"function\s+" + re.escape(fn) + r"\s*\(", text) and not re.search(
                    r"(const|let|var)\s+" + re.escape(fn) + r"\s*=", text):
                raise Invalid(f'a interface chama "{fn}", que o script nao define')
    if m.get("kind") == "panel" and not panels and not actions:
        raise Invalid('plugin "panel" precisa de "ui" (paineis ou acoes)')
    return files


AUDIO_CONTROLS = {
    "input": (), "gain": ("gain",), "mix": (),
    "delay": ("timeMs", "feedback", "dampingHz"), "allpass": ("timeMs", "feedback"),
    "lowpass": ("frequency",), "highpass": ("frequency",), "eq": ("frequency", "q", "gainDb"),
    "compressor": ("thresholdDb", "ratio", "attackMs", "releaseMs", "kneeDb", "makeupDb"),
    "limiter": ("thresholdDb", "ratio", "attackMs", "releaseMs", "kneeDb", "makeupDb"),
    "convolution": ("mix",),
}
AUDIO_NODE_FIELDS = {"mix": {"gains"}, "delay": {"maxDelayMs"}, "allpass": {"maxDelayMs"},
                     "convolution": {"impulse"}}


def check_audio(graph, folder, parameter_ids):
    """Confere a estrutura DSP. Decodificação, memória e custo são testados no app."""
    if not isinstance(graph, dict):
        raise Invalid('"audio" deve conter um grafo DSP')

    def numeric(value):
        return type(value) in (int, float) and -1e6 <= value <= 1e6

    def control(value):
        return numeric(value) or (isinstance(value, dict) and isinstance(value.get("param"), str)
                                  and value["param"] in parameter_ids
                                  and all(k == "param" or (k in ("scale", "offset") and numeric(v))
                                          for k, v in value.items()))

    impulses = graph.get("impulses", [])
    if not isinstance(impulses, list) or len(impulses) > 1:
        raise Invalid('"audio.impulses" admite no maximo uma resposta ao impulso')
    files = {}
    for item in impulses:
        name = item.get("id") if isinstance(item, dict) else None
        file = item.get("file") if isinstance(item, dict) else None
        if not isinstance(name, str) or not name or not safe_file(file) or "\\" in file or len(file.encode("utf-8")) > 240:
            raise Invalid('resposta ao impulso: use id e caminho relativo ao pacote')
        path = folder / file
        try:
            path.resolve().relative_to(folder.resolve())
        except ValueError:
            raise Invalid(f'resposta ao impulso fora do pacote: {file}')
        if not path.is_file() or not 44 <= path.stat().st_size <= 16 * 1024 * 1024:
            raise Invalid(f'resposta ao impulso ausente ou com tamanho invalido: {file}')
        files[name] = file

    nodes = graph.get("nodes")
    output = graph.get("output")
    if not isinstance(nodes, list) or not 1 <= len(nodes) <= 64 or not isinstance(output, str):
        raise Invalid('"audio" precisa de 1 a 64 nos e um id de "output"')
    dependencies = {}
    has_convolution = False
    for node in nodes:
        name = node.get("id") if isinstance(node, dict) else None
        kind = node.get("type") if isinstance(node, dict) else None
        if not isinstance(name, str) or not 1 <= len(name.encode("utf-8")) <= 64 or name in dependencies:
            raise Invalid('"audio.nodes": id ausente, repetido ou maior que 64 bytes')
        if not isinstance(kind, str) or kind not in AUDIO_CONTROLS:
            raise Invalid(f'no DSP "{name}": tipo desconhecido')
        controls = AUDIO_CONTROLS[kind]
        known = {"id", "type", "input", "inputs", *controls} | AUDIO_NODE_FIELDS.get(kind, set())
        if node.keys() - known or any(key in node and not control(node[key]) for key in controls):
            raise Invalid(f'no DSP "{name}": campo ou controle invalido')
        refs = [node["input"]] if "input" in node else node.get("inputs", [])
        if ("input" in node and "inputs" in node) or not isinstance(refs, list) \
                or not all(isinstance(ref, str) for ref in refs):
            raise Invalid(f'no DSP "{name}": use "input" ou a lista "inputs"')
        low, high = {"input": (0, 0), "mix": (1, 8)}.get(kind, (1, 1))
        if not low <= len(refs) <= high:
            raise Invalid(f'no DSP "{name}": quantidade de entradas invalida')
        if "gains" in node:
            gains = node["gains"]
            if not isinstance(gains, list) or len(gains) != len(refs) or not all(control(gain) for gain in gains):
                raise Invalid(f'no DSP "{name}": "gains" deve corresponder a "inputs"')
        if kind in ("delay", "allpass"):
            limit = node.get("maxDelayMs")
            if not numeric(limit) or not 1 <= limit <= 8000 or int(limit) != limit:
                raise Invalid(f'no DSP "{name}": "maxDelayMs" deve ser inteiro de 1 a 8000')
        if kind == "convolution":
            impulse = node.get("impulse")
            if has_convolution or not isinstance(impulse, str) or impulse not in files:
                raise Invalid(f'no DSP "{name}": o grafo admite uma convolucao com impulso declarado')
            has_convolution = True
        dependencies[name] = refs

    if output not in dependencies or any(ref not in dependencies for refs in dependencies.values() for ref in refs):
        raise Invalid('"audio": "output" e entradas devem apontar para nos declarados')
    resolved = set()
    while len(resolved) < len(dependencies):
        ready = {node for node, refs in dependencies.items() if node not in resolved and resolved.issuperset(refs)}
        if not ready:
            raise Invalid('"audio": ciclos devem usar a realimentacao de delay ou allpass')
        resolved.update(ready)
    return list(files.values())


def check_compute(manifest, folder):
    """Confere os recursos declarados. O app compila e testa os shaders."""
    buffers = manifest.get("buffers")
    compute = manifest.get("compute")
    if not isinstance(buffers, list) or not 1 <= len(buffers) <= MAX_COMPUTE_BUFFERS:
        raise Invalid(f'"buffers" deve listar de 1 a {MAX_COMPUTE_BUFFERS} buffers')
    if not isinstance(compute, dict):
        raise Invalid('"compute" deve ser um objeto')
    numeric = sum(p["type"] not in ("layer", "layerImage", "curve", "gradient") for p in manifest.get("params", []))
    if numeric > 255:
        raise Invalid('compute aceita ate 255 parametros numericos')

    def integer(value, minimum, maximum, field):
        if type(value) not in (int, float) or not minimum <= value <= maximum or int(value) != value:
            raise Invalid(f'{field} deve ser um inteiro de {minimum} a {maximum}')
        return int(value)

    counts = {}
    storage = 0
    for entry in buffers:
        name = entry.get("name") if isinstance(entry, dict) else None
        if not isinstance(name, str) or not valid_ident(name) or name in counts:
            raise Invalid('"buffers.name" deve ser um identificador valido e unico')
        if entry.get("type") not in ("vec4", "uvec4"):
            raise Invalid(f'buffer "{name}": "type" deve ser "vec4" ou "uvec4"')
        count = integer(entry.get("count"), 1, MAX_COMPUTE_ELEMENTS, f'buffer "{name}".count')
        storage += count
        if storage > MAX_COMPUTE_ELEMENTS:
            raise Invalid('"buffers" ultrapassa 4 MiB')
        counts[name] = count

    seconds = compute.get("fixedTimestep")
    if "fixedTimestep" in compute and (type(seconds) not in (int, float) or not 1 / 240 <= seconds <= 1 / 12):
        raise Invalid('"compute.fixedTimestep" deve estar entre 1/240 e 1/12 segundo')
    steps = integer(compute.get("stepsPerFrame", 1), 1, 4, "compute.stepsPerFrame")
    integer(compute.get("checkpointInterval", 30), 1, 600, "compute.checkpointInterval")
    if type(compute.get("resetOnParameterChange", True)) is not bool:
        raise Invalid('"compute.resetOnParameterChange" deve ser true ou false')

    passes = compute.get("passes")
    if not isinstance(passes, list) or not 1 <= len(passes) <= MAX_COMPUTE_PASSES:
        raise Invalid(f'"compute.passes" deve listar de 1 a {MAX_COMPUTE_PASSES} passes')
    files = []
    invocations = 0
    dispatch_elements = max(counts.values())
    for index, entry in enumerate(passes):
        where = f"compute.passes[{index}]"
        shader = entry.get("shader") if isinstance(entry, dict) else None
        if not safe_file(shader) or not shader.endswith(".comp") or len(shader) < 6 or ".." in shader or "\\" in shader or "\0" in shader:
            raise Invalid(f'{where}: "shader" deve indicar um arquivo .comp do pacote')
        path = folder / shader
        if not path.is_file() or path.stat().st_size > MAX_SIMULATION_SHADER_BYTES:
            raise Invalid(f"{where}: {shader} ausente ou maior que 128 KiB")
        if "aurea_compute" not in path.read_text(encoding="utf-8", errors="replace"):
            raise Invalid(f"{where}: {shader} deve definir void aurea_compute(uint index)")
        group = integer(entry.get("workgroupSize", 64), 32, 128, f"{where}.workgroupSize")
        if group not in (32, 64, 128):
            raise Invalid(f'{where}: "workgroupSize" aceita 32, 64 ou 128')
        integer(entry.get("elements", dispatch_elements), 1, dispatch_elements, f"{where}.elements")
        for name in ("reads", "writes"):
            refs = entry.get(name, list(counts))
            if (not isinstance(refs, list) or (name == "writes" and not refs)
                    or not all(isinstance(ref, str) and ref in counts for ref in refs)
                    or len(set(refs)) != len(refs)):
                raise Invalid(f'{where}: "{name}" deve listar buffers declarados sem repetir')
        invocations += ((dispatch_elements + group - 1) // group) * group
        files.append(shader)
    if invocations * steps > MAX_COMPUTE_INVOCATIONS:
        raise Invalid(f"compute ultrapassa {MAX_COMPUTE_INVOCATIONS} invocacoes por quadro")
    return files


def check(folder):
    folder = Path(folder)
    manifest_path = folder / "plugin.json"
    if not manifest_path.is_file():
        raise Invalid("plugin.json ausente na pasta")
    raw = manifest_path.read_bytes()
    if len(raw) > MAX_MANIFEST_BYTES:
        raise Invalid("plugin.json maior que 4 MB")
    try:
        m = json.loads(raw.decode("utf-8-sig"))
    except (UnicodeDecodeError, json.JSONDecodeError) as e:
        raise Invalid(f"plugin.json invalido: {e}")
    if not isinstance(m, dict):
        raise Invalid("plugin.json invalido: a raiz deve ser um objeto")
    fmt = m.get("aureaPlugin")
    if fmt not in (1, 2, 3, 3.1, 3.2):
        raise Invalid('falta "aureaPlugin": 1, 2, 3, 3.1 ou 3.2 (versao do formato)')
    if not isinstance(m.get("id"), str) or not ID_RE.match(m["id"]) or m["id"][0] == "." or m["id"][-1] == "." \
            or ".." in m["id"]:
        raise Invalid(f'"id" invalido "{m.get("id")}": use 3 a 64 caracteres a-z, 0-9, ".", "_" ou "-"')
    if not isinstance(m.get("version"), str) or not VERSION_RE.match(m["version"]):
        raise Invalid('"version" deve ser "x.y.z" (ex.: "1.0.0")')
    check_text(m.get("name"), "name")
    check_text(m.get("description"), "description", required=False)
    kind = m.get("kind")
    if kind not in SHADER_KINDS + ("stack", "panel", "audio"):
        raise Invalid('"kind" deve ser "shader", "shader3d", "stack", "panel", "audio" ou "compute"')
    compute = kind == "compute" or "compute" in m or "buffers" in m
    if compute and (fmt != 3.2 or kind not in SHADER_KINDS):
        raise Invalid('compute exige um shader do formato 3.2')
    if kind == "panel" and fmt < 2:
        raise Invalid('"kind": "panel" pede "aureaPlugin": 2')
    if kind == "audio" and fmt < 3:
        raise Invalid('"kind": "audio" pede "aureaPlugin": 3')
    params = m.get("params", [])
    if not isinstance(params, list):
        raise Invalid('"params" deve ser uma lista')
    if "sceneDepth" in m and (fmt < 3.1 or kind != "shader3d" or m["sceneDepth"] not in ("full", "half")):
        raise Invalid('"sceneDepth" aceita "full" ou "half" em shader3d do formato 3.1')
    if "parameterStorage" in m and (fmt < 3.1 or kind not in SHADER_KINDS
                                    or m["parameterStorage"] not in ("uniform", "texture")):
        raise Invalid('"parameterStorage" aceita "uniform" ou "texture" em shaders do formato 3.1')
    texture_params = m.get("parameterStorage") == "texture"
    scene_depth = "sceneDepth" in m
    param_limit = MAX_PARAMS
    if kind == "shader3d" and not texture_params:
        param_limit = MAX_SHADER3D_PARAMS - (5 if scene_depth else 0)
    elif kind in SHADER_KINDS and not texture_params:
        param_limit = MAX_SHADER_PARAMS
    uses = m.get("uses", [])
    if not isinstance(uses, list) or any(u not in ("history", "audio") for u in uses):
        raise Invalid('"uses" aceita history e audio')
    occupied = sum(CURVE_SLOTS if isinstance(p, dict) and p.get("type") == "curve" else GRADIENT_SLOTS
                   if isinstance(p, dict) and p.get("type") == "gradient" else 1 for p in params) + ("audio" in uses)
    if kind in SHADER_KINDS and occupied > param_limit:
        raise Invalid(f"os parametros ocupam {occupied} posicoes (limite {param_limit})")
    if len(params) > MAX_PARAMS:
        raise Invalid(f"{len(params)} parametros (limite {MAX_PARAMS})")
    ids = [check_param(p, i, audio=(kind == "audio")) for i, p in enumerate(params)]
    v3_params = [p for p in params if isinstance(p, dict) and p.get("type") in ("curve", "gradient", "layerImage")]
    if v3_params and (fmt < 3 or kind not in SHADER_KINDS):
        raise Invalid('parametros curve, gradient e layerImage pedem "aureaPlugin": 3 e um plugin "shader"')
    if ("uses" in m or "frameScript" in m) and (fmt < 3 or kind not in SHADER_KINDS):
        raise Invalid('"uses" e "frameScript" pedem "aureaPlugin": 3 e um plugin "shader"')
    layers = sum(1 for p in params if isinstance(p, dict) and p.get("type") == "layer")
    if layers and kind != "shader3d":
        raise Invalid('parametro "layer" so em plugin "kind": "shader3d"')
    if layers > MAX_LAYER_PARAMS:
        raise Invalid(f'{layers} parametros "layer" (limite {MAX_LAYER_PARAMS})')
    if len(set(ids)) != len(ids):
        raise Invalid("parametro repetido")
    files = ["plugin.json"]
    if kind == "panel" and params:
        raise Invalid('plugin "panel" nao tem "params" (os controles ficam em "ui")')
    files += check_v2(m, folder, fmt)
    if "frameScript" in m:
        frame = m["frameScript"]
        if not safe_file(frame) or not frame.lower().endswith(".js") or not (folder / frame).is_file():
            raise Invalid(f'"frameScript": arquivo .js ausente ou invalido: {frame}')
        if not re.search(r"function\s+onFrame\s*\(", (folder / frame).read_text(encoding="utf-8", errors="replace")):
            raise Invalid(f'{frame} nao define function onFrame(f)')
        files.append(frame)
    if kind == "panel":
        pass
    elif kind == "audio":
        files += check_audio(m.get("audio"), folder, set(ids))
    elif kind in SHADER_KINDS:
        passes = m.get("passes")
        if not isinstance(passes, list) or not passes:
            raise Invalid(f'plugin "shader" precisa de "passes" (1 a {MAX_PASSES})')
        if len(passes) > MAX_PASSES:
            raise Invalid(f"{len(passes)} passes (limite {MAX_PASSES})")
        # 0.4.6: "textures" (o getFile do GLSL): imagens do pacote.
        textures = m.get("textures", {})
        if not isinstance(textures, dict) or len(textures) > MAX_TEXTURES:
            raise Invalid(f'"textures" deve ser um objeto nome -> arquivo (ate {MAX_TEXTURES})')
        for name, t in textures.items():
            where = f'textura "{name}"'
            if not valid_ident(name) or name in ids:
                raise Invalid(f"{where}: nome invalido ou igual a um parametro")
            tf = t if isinstance(t, str) else t.get("file") if isinstance(t, dict) else None
            if not isinstance(tf, str) or not safe_file(tf) or not tf.lower().endswith((".png", ".jpg", ".jpeg")):
                raise Invalid(f"{where}: use um .png/.jpg dentro do pacote")
            if not (folder / tf).is_file():
                raise Invalid(f"{where}: arquivo ausente: {tf}")
            if (folder / tf).stat().st_size > MAX_TEXTURE_BYTES:
                raise Invalid(f"{where}: {tf} maior que 64 MB")
            if isinstance(t, dict):
                if t.get("colorSpace", "color") not in ("color", "data"):
                    raise Invalid(f'{where}: "colorSpace" deve ser "color" ou "data"')
                if t.get("filter", "linear") not in ("linear", "nearest"):
                    raise Invalid(f'{where}: "filter" deve ser "linear" ou "nearest"')
                if t.get("wrap", "clamp") not in ("clamp", "repeat", "mirror"):
                    raise Invalid(f'{where}: "wrap" deve ser "clamp", "repeat" ou "mirror"')
            files.append(tf)
        targets = []
        for i, p in enumerate(passes):
            where = f"passe {i + 1}"
            shader = p.get("shader") if isinstance(p, dict) else None
            if not isinstance(shader, str) or not shader or shader.startswith(("/", "\\")) or ":" in shader \
                    or any(part in ("", ".", "..") for part in re.split(r"[/\\]", shader)):
                raise Invalid(f'{where}: caminho de shader invalido "{shader}"')
            path = folder / shader
            if not path.is_file():
                raise Invalid(f"{where}: arquivo de shader ausente: {shader}")
            if path.stat().st_size > MAX_SHADER_BYTES:
                raise Invalid(f"{where}: {shader} maior que 1 MB")
            if compute and path.stat().st_size > MAX_SIMULATION_SHADER_BYTES:
                raise Invalid(f"{where}: {shader} maior que 128 KiB")
            if "aurea_main" not in path.read_text(encoding="utf-8", errors="replace"):
                raise Invalid(f"{where}: {shader} nao define vec4 aurea_main(vec2 uv)")
            files.append(shader)
            last = i + 1 == len(passes)
            target = p.get("target")
            if target is not None:
                if last:
                    raise Invalid('o ultimo passe nao tem "target": ele e a saida do efeito')
                if not isinstance(target, str) or not valid_ident(target) or target in targets:
                    raise Invalid(f'{where}: "target" invalido ou repetido')
            elif not last:
                raise Invalid(f'{where}: falta "target" (so o ultimo passe escreve a saida)')
            scale = p.get("scale", 1)
            if not isinstance(scale, (int, float)) or not 0.125 <= scale <= 1:
                raise Invalid(f'{where}: "scale" deve estar entre 0.125 e 1')
            inputs = p.get("inputs", {})
            extra = len(uses) + texture_params + scene_depth
            extra += sum(1 for p in params if isinstance(p, dict) and p.get("type") == "layerImage")
            if not isinstance(inputs, dict) or len(inputs) + len(textures) + extra > MAX_INPUTS:
                raise Invalid(f'{where}: entradas + texturas passam de {MAX_INPUTS}')
            for name, src in inputs.items():
                if not valid_ident(name) or name in ids or name in textures:
                    raise Invalid(f'{where}: entrada com nome invalido "{name}"')
                if src != "source" and src not in targets:
                    raise Invalid(f'{where}: entrada "{name}" le "{src}", que nao e "source" nem o target de um passe anterior')
            if target:
                targets.append(target)
        margin = m.get("margin", 0)
        if not isinstance(margin, (int, float)) or not 0 <= margin <= MAX_MARGIN:
            raise Invalid(f'"margin" deve estar entre 0 e {MAX_MARGIN} (px da camada)')
        if m.get("colorSpace", "linear") not in ("linear", "srgb"):
            raise Invalid('"colorSpace" deve ser "linear" ou "srgb"')
        if compute:
            files += check_compute(m, folder)
    else:
        stack = m.get("stack")
        if not isinstance(stack, list) or not stack or len(stack) > MAX_STACK:
            raise Invalid(f'plugin "stack" precisa de "stack" (1 a {MAX_STACK} efeitos embutidos)')
        for i, step in enumerate(stack):
            effect = step.get("effect") if isinstance(step, dict) else None
            if not isinstance(effect, str) or not effect.startswith("aurea."):
                raise Invalid(f'stack[{i}]: falta "effect" (chave de um efeito embutido, ex.: aurea.blur.gaussian)')
            if effect.startswith(UNSTACKABLE_PREFIXES) or effect in UNSTACKABLE:
                raise Invalid(f"stack[{i}] ({effect}): este efeito nao pode entrar numa pilha")
            if not isinstance(step.get("set", {}), dict):
                raise Invalid(f'stack[{i}]: "set" deve ser um objeto parametro -> valor')
    # Outros arquivos da pasta (licença, imagens de documentação) vão junto.
    for path in sorted(folder.rglob("*")):
        rel = path.relative_to(folder).as_posix()
        if path.is_file() and rel not in files and not rel.startswith(".") and "/." not in rel:
            files.append(rel)
    return m, files


def pack(folder, output):
    m, files = check(folder)
    # 0.4.6: plugin.getFile() le QUALQUER arquivo do pacote: tudo da pasta vai
    # junto (menos ocultos, .cache e o proprio pacote de saida).
    output = Path(output)
    root = Path(folder)
    extra = []
    for path in sorted(root.rglob("*")):
        rel = path.relative_to(root).as_posix()
        if not path.is_file() or any(part.startswith(".") for part in rel.split("/")):
            continue
        if path.resolve() == output.resolve() or rel.endswith(".aureaplugin"):
            continue
        extra.append(rel)
    files = list(dict.fromkeys(list(files) + extra))
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as z:
        for rel in files:
            info = zipfile.ZipInfo(rel, date_time=(2026, 1, 1, 0, 0, 0))   # pacote reprodutível
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, (Path(folder) / rel).read_bytes())
    if output.stat().st_size > MAX_PACKAGE_BYTES:
        output.unlink()
        raise Invalid("pacote maior que 512 MB")
    return m, files


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("folder", help="pasta com plugin.json")
    ap.add_argument("-o", "--output", help="arquivo .aureaplugin (padrao: <pasta>.aureaplugin)")
    ap.add_argument("--check", action="store_true", help="so confere, nao empacota")
    args = ap.parse_args()
    folder = Path(args.folder)
    try:
        if args.check:
            m, files = check(folder)
            print(f"ok: {m['id']} {m['version']} ({m['kind']}, {len(files)} arquivos)")
            return 0
        output = Path(args.output) if args.output else folder.with_suffix(".aureaplugin")
        m, files = pack(folder, output)
        print(f"ok: {output} ({m['id']} {m['version']}, {len(files)} arquivos)")
        return 0
    except Invalid as e:
        print(f"erro: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
