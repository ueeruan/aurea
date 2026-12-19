#version 450
// =============================================================================
//  Aurea / shaders / effects / face_rig_part.frag
//
//  Parte do Rig 2D separado: a parte amostrada no ponto de repouso.
//   - modo 1 (branco/íris do olho): a pálpebra CORTA o olho acima da linha
//     dela (a pele de baixo já está preenchida na camada do rosto); espelho de
//     `lid_line` em src/effects/FaceRigParts.cpp;
//   - modo 2 (boca de projeto antigo): a faixa da linha que estica vira o miolo;
//   - modo 3 (traço de desenho): a boca é uma curva de tinta no tamanho do rosto;
//   - modo 5 (cílios de desenho): descem e viram o arco do olho fechado;
//   - modo 4 (lábios): a boca fechada abre pela linha medida entre
//     os lábios — o de cima sobe, o de baixo desce, os cantos ficam presos — e o
//     miolo aparece entre eles (cavidade, dentes e língua).
// =============================================================================
#include "../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_rest;
layout(location = 2) in vec2 v_pos;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 region;
    vec4 inputRegion;
    vec4 info;
    vec4 eye;       // centro xy, meia largura, meia altura (px de repouso da parte)
    vec4 lid;       // fechamento, topo e linha de baixo (frações do raio y), modo
    vec4 mouth;     // boca: centro xy, meia largura, meia altura; íris: xy = o olhar (px)
    vec4 mouthK;    // abertura, topo e base da faixa da linha; w = formato (−1 "o" .. 1 "i")
    vec4 mouthUv;   // linha da boca (uv); modo 3: meia largura, sorriso, traço, raio do rosto; modo 5: cor e traço
    vec4 mouthLine; // inclinação, curva, espessura do traço / altura dos lábios (px)
    vec4 frame;     // moldura da imagem (px da parte); z <= x = sem moldura
} p;

vec3 straight(vec4 c) { return c.rgb / max(c.a, 1e-3); }

float lid_line(float x) {
    const vec2 c = p.eye.xy;
    const vec2 s = max(p.eye.zw, vec2(0.5));
    const float top = c.y + p.lid.y * s.y;
    const float low = c.y + max(p.lid.z, p.lid.y + 0.1) * s.y;
    const float u = (x - c.x) / (1.1 * s.x);
    const float uu = min(u * u, 1.0);
    const float arc = top + (c.y - top) * 0.8 * uu - 0.15 * s.y;
    const float lowArc = low - (low - c.y) * 0.3 * uu;
    // mouth.zw (só nas peças do olho): a pálpebra inclinada da cara de bravo.
    return arc + clamp(p.lid.x, 0.0, 1.0) * (lowArc - arc) + p.mouth.z * clamp(p.mouth.w * (x - c.x) / s.x, -1.2, 1.0);
}

vec4 rest_tex(vec2 at) { return texture(u_tex0, (at - p.inputRegion.xy) / p.inputRegion.zw); }
vec3 lin(vec3 srgb) { return pow(srgb, vec3(2.2)); }

float lip_line(float u) { return p.mouth.y + p.mouth.z * (p.mouthLine.x * u + p.mouthLine.y * u * u); }

// Boca redonda ("o", "u"): 0..1.
float round_mouth() { return clamp(-p.mouthK.w, 0.0, 1.0); }

// Borda de cima (x) e de baixo (y) do vão na coluna u (-1..1 = canto a canto).
// Redonda, o vão vira uma elipse e o lábio de cima sobe tanto quanto o de baixo desce.
vec2 lips_at(float u) {
    const float r = round_mouth();
    const float k = max(1.0 - pow(abs(u), 2.3), 0.0), e = sqrt(max(1.0 - u * u, 0.0));
    const float full = p.mouthK.y + p.mouthK.z;
    const vec2 h = mix(p.mouthK.yz, vec2(0.42, 0.58) * full, r);
    return lip_line(u) + vec2(-h.x * mix(k, e, r), h.y * mix(pow(k, p.lid.w > 3.5 ? 0.85 : 0.6), e, r));
}

vec4 open_mouth(bool lips) {
    const float open = clamp(p.mouthK.x, 0.0, 1.0);
    const float w = max(p.mouth.z, 0.5);
    const float narrow = 1.0 - (lips ? 0.07 : 0.12) * open;
    const float x = p.mouth.x + (v_rest.x - p.mouth.x) / narrow;
    const float y = v_rest.y;
    const float u = (x - p.mouth.x) / w;
    const float aa = max(0.5 * (fwidth(v_rest.x) + fwidth(v_rest.y)), 1e-3);
    const vec2 e = lips_at(u);
    const float line = lip_line(u);
    const float gap = e.y - e.x;
    // Cada lábio anda inteiro: a metade de cima sobe e a de baixo desce.
    const float srcY = y < 0.5 * (e.x + e.y) ? y + (line - e.x) : y - (e.y - line);
    vec4 c = rest_tex(vec2(x, srcY));
    if (lips) {
        // A beirada do recorte é pele: some ao abrir, senão marca os cantos.
        float around = 0.0;
        for (int i = 0; i < 8; ++i) {
            const float a = 0.7853982 * float(i);
            around += rest_tex(vec2(x, srcY) + 0.12 * w * vec2(cos(a), sin(a))).a;
        }
        c *= mix(1.0, smoothstep(0.45, 0.95, around / 8.0), smoothstep(0.0, 0.12, open));
    }
    // Distância até as bordas, pela inclinação delas.
    const float h = 0.02;
    const vec2 slope = (lips_at(u + h) - lips_at(u - h)) / (2.0 * h * w * narrow);
    const vec2 d = vec2(y - e.x, e.y - y) / sqrt(vec2(1.0) + slope * slope);
    const float edge = min(d.x, d.y);
    const float inside = smoothstep(-0.5 * aa, 0.5 * aa, edge) * smoothstep(0.0, 1.5 * aa, gap);
    const float full = max(p.mouthK.y + p.mouthK.z, 1e-3);
    const float bottom = p.mouth.y + p.mouthK.z;
    // Dentes e língua só aparecem quando a boca abre bem.
    const float wide = smoothstep(0.22, 0.55, full / w);
    const float k = max(1.0 - u * u, 0.0);
    const vec2 t = vec2(u / 0.66, (y - (bottom + 0.10 * full)) / (0.58 * full));
    const float tongueD = (1.0 - length(t)) * 0.5 * full;
    if (lips) {
        // Foto: a luz do miolo vem da cor do lábio de baixo.
        vec4 s = vec4(0.0);
        for (int i = -1; i <= 1; ++i) {
            const float at = 0.4 * float(i);
            s += rest_tex(vec2(p.mouth.x + at * w, lip_line(at) + 0.22 * p.mouthLine.z));
        }
        const vec3 lip = s.rgb / max(s.a, 1e-3);
        const float light = dot(lip, vec3(0.2126, 0.7152, 0.0722));
        const float soft = max(0.06 * full, aa);
        const float talk = smoothstep(0.38, 0.75, full / w);
        vec3 m = lip * vec3(0.10, 0.045, 0.045);
        m = mix(m, lip * vec3(0.62, 0.42, 0.44), smoothstep(-soft, 4.0 * soft, tongueD) * talk);
        // Dentes: a cor da luz da cena, na sombra do lábio de cima e sumindo nos cantos.
        const float rim = 0.24 * full * sqrt(k);
        const float teeth = 1.0 - smoothstep(rim - 0.6 * soft, rim + 0.4 * soft, y - e.x);
        const vec3 enamel = mix(vec3(light), lip, 0.35) * vec3(2.6, 2.7, 2.5) * (0.35 + 0.65 * smoothstep(0.0, rim, y - e.x));
        m = mix(m, enamel * k, teeth * talk * smoothstep(0.05, 0.6, k));
        // O vão escurece perto dos lábios (oclusão).
        m *= mix(0.35, 1.0, smoothstep(0.0, 0.16 * full, edge));
        const float blend = smoothstep(-max(0.03 * full, 0.5 * aa), max(0.03 * full, 0.5 * aa), edge) * smoothstep(0.0, 1.5 * aa, gap);
        return mix(c, vec4(clamp(m, 0.0, 1.0), 1.0), blend);
    }
    return c;
}

// Boca de desenho: uma curva de tinta no tamanho do rosto. Sorri, abre e fala;
// em repouso é a própria imagem. mouthUv = meia largura, sorriso, traço, raio do rosto.
vec4 drawn_mouth() {
    const float open = clamp(p.mouthK.x, 0.0, 1.0), rnd = round_mouth();
    // "O" não sorri: os cantos se juntam e o arco do riso some.
    const float smile = clamp(p.mouthUv.y, -1.0, 1.0) * (1.0 - 0.85 * rnd), happy = max(smile, 0.0);
    const float act = max(max(open, abs(smile)), 0.6 * abs(p.mouthK.w));
    const float W = max(p.mouthUv.x, 1.0), w0 = max(p.mouth.z, 0.5);
    const float aa = max(0.5 * (fwidth(v_rest.x) + fwidth(v_rest.y)), 1e-3);
    const float grow = smoothstep(0.0, 0.25, act);
    const float pen = 0.5 * mix(p.mouthLine.z, p.mouthUv.z, grow);
    const float u = (v_rest.x - p.mouth.x) / W, uc = clamp(u, -1.0, 1.0);
    // A linha entre os lábios: a do desenho mais o sorriso nos cantos.
    const float keep = w0 * mix(1.0, 0.35, grow), lift = (smile > 0.0 ? 0.34 : 0.26) * smile * W;
    const float line = p.mouth.y + keep * (p.mouthLine.x * uc + p.mouthLine.y * uc * uc) - lift * (uc * uc - 0.4);
    const float y = v_rest.y;
    const float full = p.mouthK.y + p.mouthK.z;
    const vec2 here = vec2(v_rest.x - p.mouth.x, y);
    // Distância verdadeira até as duas bordas (trechos retos, mais juntos nos cantos).
    float dist = 1e6, upper = line, lower = line;
    vec2 lastU = vec2(0.0), lastL = vec2(0.0);
    const vec2 hgt = mix(p.mouthK.yz, vec2(0.45, 0.55) * full, rnd);
    for (int i = 0; i <= 18; ++i) {
        const float ui = -cos(3.14159265 * float(i) / 18.0);
        const float ki = mix(max(1.0 - pow(abs(ui), 2.4), 0.0), max(1.0 - ui * ui, 0.0), rnd);
        const float li = p.mouth.y + keep * (p.mouthLine.x * ui + p.mouthLine.y * ui * ui) - lift * (ui * ui - 0.4);
        // Rindo, o de cima fica reto e o de baixo arredonda (um "D" deitado).
        const vec2 pu = vec2(ui * W, li - hgt.x * (1.0 - 0.8 * happy) * sqrt(ki));
        const vec2 pl = vec2(ui * W, li + hgt.y * mix(sqrt(ki), pow(ki, 0.8), happy));
        if (i > 0) {
            const vec2 eu = pu - lastU, el = pl - lastL, au = here - lastU, al = here - lastL;
            const float tu = clamp(dot(au, eu) / max(dot(eu, eu), 1e-6), 0.0, 1.0), tl = clamp(dot(al, el) / max(dot(el, el), 1e-6), 0.0, 1.0);
            dist = min(dist, min(length(au - eu * tu), length(al - el * tl)));
            if (here.x >= lastU.x && here.x < pu.x) {
                const float at = (here.x - lastU.x) / max(pu.x - lastU.x, 1e-6);
                upper = mix(lastU.y, pu.y, at);
                lower = mix(lastL.y, pl.y, at);
            }
        }
        lastU = pu;
        lastL = pl;
    }
    const float gap = lower - upper;
    const float edge = abs(u) < 1.0 && y > upper && y < lower ? dist : -dist;
    const float inMouth = smoothstep(-0.5 * aa, 0.5 * aa, edge) * smoothstep(0.0, 1.5 * aa, full);
    vec4 s = vec4(0.0);
    for (int i = -2; i <= 2; ++i) {
        const float at = 0.3 * float(i);
        s += rest_tex(vec2(p.mouth.x + at * w0, p.mouth.y + w0 * (p.mouthLine.x * at + p.mouthLine.y * at * at)));
    }
    // Traço fino perde a cor no serrilhado: grande, ele volta a ser tinta.
    vec3 ink = s.a > 0.2 ? s.rgb / s.a : lin(vec3(0.35, 0.16, 0.16));
    const float lum = dot(ink, vec3(0.2126, 0.7152, 0.0722));
    ink *= mix(1.0, min(1.0, 0.035 / max(lum, 1e-3)), grow);
    vec3 m = lin(vec3(0.52, 0.13, 0.17));
    const float wide = smoothstep(0.16, 0.42, gap / W);
    const vec2 t = vec2(u / 0.72, (y - (lower + 0.10 * full)) / max(0.52 * full, 1e-3));
    m = mix(m, lin(vec3(0.93, 0.47, 0.48)), smoothstep(-0.5 * aa, 0.5 * aa, (1.0 - length(t)) * 0.5 * full) * wide);
    // Dentes: um filete falando, a fileira toda no riso.
    const float teethH = mix(0.16, 0.42, happy) * (1.0 - 0.7 * rnd) * gap;
    m = mix(m, lin(vec3(0.99, 0.975, 0.965)), (1.0 - smoothstep(teethH - 0.5 * aa, teethH + 0.5 * aa, y - upper)) * max(wide, happy * smoothstep(0.05, 0.15, gap / W)));
    vec4 o = vec4(m, 1.0) * inMouth;
    // O traço: em volta da boca aberta; fechada, a própria linha, de pontas redondas.
    const float ring = 1.0 - smoothstep(pen - 0.5 * aa, pen + 0.5 * aa, dist);
    o = mix(o, vec4(ink, 1.0), ring);
    return mix(rest_tex(v_rest), o, smoothstep(0.0, 0.08, act));
}

// Cílios de desenho: descem com a pálpebra e, fechado o olho, viram um arco de
// tinta — para baixo no repouso, para cima no sorriso.
vec4 drawn_lash() {
    const float k = clamp(p.lid.x, 0.0, 1.0);
    const vec2 c = p.eye.xy, s = max(p.eye.zw, vec2(0.5));
    const float top = c.y + p.lid.y * s.y, low = c.y + max(p.lid.z, p.lid.y + 0.1) * s.y;
    const float a = (v_rest.x - c.x) / (1.1 * s.x), aa2 = min(a * a, 1.0);
    const float arc = top + (c.y - top) * 0.8 * aa2;
    const float drop = k * (low - top) * (1.0 - 0.45 * aa2) * (1.0 - smoothstep(1.9, 2.6, abs(a)));
    const vec4 tex = rest_tex(vec2(v_rest.x, arc + (v_rest.y - arc - drop) / (1.0 - 0.7 * k)));
    const float shut = smoothstep(0.80, 0.92, k);
    if (shut <= 0.0) return tex;
    const float aa = max(0.5 * (fwidth(v_rest.x) + fwidth(v_rest.y)), 1e-3);
    const float bend = mix(0.20, -0.42, smoothstep(0.35, 0.85, p.mouth.x)) * s.x;
    const float side = p.mouth.y * (v_rest.x - c.x) / s.x;          // + = canto de fora
    const float u = side / (side > 0.0 ? 1.12 : 0.98), uc = clamp(u, -1.0, 1.0);
    const float base = mix(c.y, low, 0.62);
    const float y = base + bend * (0.5 - uc * uc);
    const float slope = -2.0 * bend * uc / s.x;
    const float pen = p.mouthUv.w * (1.0 - 0.45 * uc * uc + 0.25 * uc);
    const float d = length(vec2(max(abs(u) - 1.0, 0.0) * s.x, (v_rest.y - y) / sqrt(1.0 + slope * slope)));
    return mix(tex, vec4(p.mouthUv.xyz, 1.0) * (1.0 - smoothstep(pen - 0.5 * aa, pen + 0.5 * aa, d)), shut);
}

void main() {
    vec4 c = texture(u_tex0, v_uv);
    const float mode = p.lid.w;
    if (mode > 0.5 && mode < 1.5) {
        // Olho fechando: só o que está abaixo da pálpebra aparece; fechado de todo, nada.
        const float k = clamp(p.lid.x, 0.0, 1.0);
        const vec2 at = v_rest + p.mouth.xy;
        const float line = lid_line(at.x);
        // Com o olho aberto a pálpebra não corta nada (repouso = a imagem).
        const float lid = smoothstep(line - 0.6, line + 0.6, at.y) * (1.0 - smoothstep(0.92, 1.0, k));
        c *= mix(1.0, lid, smoothstep(0.0, 0.04, k));
        // Olhando para o lado, a íris some no canto do olho, não passa por cima da pele.
        const vec2 e = abs(at - p.eye.xy) / max(p.eye.zw * 1.06, vec2(0.5));
        const float inside = 1.0 - smoothstep(0.92, 1.06, pow(pow(e.x, 2.6) + pow(e.y, 2.6), 1.0 / 2.6));
        // E só leva junto o que estava dentro do olho no repouso: a pele da pálpebra
        // e o traço do canto que caíram na camada da íris não entram no olho.
        const vec2 e0 = abs(v_rest - p.eye.xy) / max(p.eye.zw * 0.98, vec2(0.5));
        const float home = 1.0 - smoothstep(0.86, 1.0, pow(pow(e0.x, 2.6) + pow(e0.y, 2.6), 1.0 / 2.6));
        c *= mix(1.0, inside * home, smoothstep(0.0, 1.5, length(p.mouth.xy)));
    } else if (mode > 4.5) {
        c = drawn_lash();
    } else if (mode > 2.5) {
        c = mode > 3.5 ? open_mouth(true) : drawn_mouth();
    } else if (mode > 1.5) {
        const float open = p.mouthK.x;
        if (open > 0.0 && v_rest.y >= p.mouthK.y && v_rest.y <= p.mouthK.z && c.a > 0.0) {
            const float wx = 1.0 - smoothstep(0.7, 1.2, abs(v_rest.x - p.mouth.x) / max(p.mouth.z, 0.5));
            const float t = (v_rest.y - p.mouthK.y) / max(p.mouthK.z - p.mouthK.y, 1e-3);
            const float inner = smoothstep(0.0, 0.2, t) * (1.0 - smoothstep(0.8, 1.0, t));
            const vec3 lineS = straight(texture(u_tex0, p.mouthUv.xy));
            // Miolo escuro avermelhado; dentes no alto da faixa, língua embaixo.
            vec3 inside = mix(lineS * 0.6, vec3(0.30, 0.06, 0.08), 0.6);
            // Dentes e língua só quando a boca abre bem (boca pouco aberta: só o miolo).
            const float wide = smoothstep(0.4, 1.0, open);
            inside = mix(inside, vec3(0.95, 0.93, 0.90), (1.0 - smoothstep(0.05, 0.35, t)) * 0.45 * wide);
            inside = mix(inside, vec3(0.82, 0.38, 0.40), smoothstep(0.55, 0.95, t) * 0.5 * wide);
            const float amt = smoothstep(0.0, 0.3, open) * wx * (0.4 + 0.6 * inner);
            c.rgb = mix(c.rgb, clamp(inside, 0.0, 1.0) * c.a, amt);
        }
    }
    if (p.info.z != 0.0 || p.info.w != 0.0) {
        // Recorte em pé de uma imagem inclinada: frame = centro e meia medida da moldura.
        const vec2 d = v_pos - p.frame.xy;
        const vec2 q = p.frame.zw - abs(vec2(p.info.z * d.x - p.info.w * d.y, p.info.w * d.x + p.info.z * d.y));
        const vec2 px = max(fwidth(v_pos), vec2(1e-3));
        const vec2 k = clamp(q / max(px.x, px.y) + 0.5, 0.0, 1.0);
        c *= k.x * k.y;
    } else if (p.frame.z > p.frame.x) {
        const vec2 px = max(fwidth(v_pos), vec2(1e-3));
        const vec2 in0 = clamp((v_pos - p.frame.xy) / px + 1.0, 0.0, 1.0), in1 = clamp((p.frame.zw - v_pos) / px + 1.0, 0.0, 1.0);
        c *= in0.x * in0.y * in1.x * in1.y;
    }
    o_color = c;
}
