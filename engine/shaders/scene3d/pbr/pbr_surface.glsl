// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_surface.glsl
//
//  Superfície procedural (AUREA_PROC): os desenhos da biblioteca de materiais
//  (madeira, mármore, couro…) e as imperfeições (riscos, poeira, digitais,
//  desgaste nas bordas). Tudo nasce da POSIÇÃO da malha em repouso: não precisa
//  de UV nem de imagem e acompanha o objeto quando ele anda ou dobra.
//
//  O relevo usa o gradiente ANALÍTICO do ruído levado à tela pelas derivadas da
//  posição (superfície perturbada de Mikkelsen, 2010): sem blocos de 2×2.
//  Cada escala some quando chega perto de um pixel (não cintila tocando).
// =============================================================================
#ifndef AUREA_PBR_SURFACE_GLSL
#define AUREA_PBR_SURFACE_GLSL

#define SURFACE_WOOD     1
#define SURFACE_MARBLE   2
#define SURFACE_CONCRETE 3
#define SURFACE_LEATHER  4
#define SURFACE_FABRIC   5
#define SURFACE_FLAKES   6
#define SURFACE_ICE      7
#define SURFACE_RIPPLES  8
#define SURFACE_GRAIN    9
#define SURFACE_SKIN     10

float surface_hash(vec3 c) {
    c = fract(c * vec3(0.1031, 0.1030, 0.0973));
    c += dot(c, c.yxz + 33.33);
    return fract((c.x + c.y) * c.z);
}

vec3 surface_hash3(vec3 c) {
    c = fract(c * vec3(0.1031, 0.1030, 0.0973));
    c += dot(c, c.yxz + 33.33);
    return fract((c.xxy + c.yxx) * c.zyx);
}

float surface_fade(float footprint) { return 1.0 - smoothstep(0.35, 1.0, footprint); }

// Ruído de valor 3D: x = −0,5..0,5; yzw = gradiente.
vec4 surface_noise(vec3 p) {
    vec3 c = floor(p), f = p - c;
    vec3 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec3 dw = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float a = surface_hash(c), b = surface_hash(c + vec3(1, 0, 0));
    float d = surface_hash(c + vec3(0, 1, 0)), e = surface_hash(c + vec3(1, 1, 0));
    float g = surface_hash(c + vec3(0, 0, 1)), h = surface_hash(c + vec3(1, 0, 1));
    float i = surface_hash(c + vec3(0, 1, 1)), j = surface_hash(c + vec3(1, 1, 1));
    // Bilinear em x e y para as duas fatias de z, com as derivadas.
    vec2 x0 = mix(vec2(a, g), vec2(b, h), w.x), x1 = mix(vec2(d, i), vec2(e, j), w.x);
    vec2 s = mix(x0, x1, w.y);
    vec2 dx = mix(vec2(b - a, h - g), vec2(e - d, j - i), w.y) * dw.x;
    vec2 dy = (x1 - x0) * dw.y;
    return vec4(mix(s.x, s.y, w.z) - 0.5, mix(dx.x, dx.y, w.z), mix(dy.x, dy.y, w.z), (s.y - s.x) * dw.z);
}

// Soma de escalas: cada uma com metade da força e o dobro da frequência.
vec4 surface_fbm(vec3 p, int octaves, float footprint) {
    vec4 sum = vec4(0.0);
    float gain = 0.5, scale = 1.0;
    for (int k = 0; k < 4; ++k) {
        float fade = surface_fade(footprint * scale);
        if (k >= octaves || fade <= 0.0) break;
        vec4 n = surface_noise(p * scale + float(k) * 17.3);
        sum += gain * fade * vec4(n.x, n.yzw * scale);
        gain *= 0.5;
        scale *= 2.03;
    }
    return sum;
}

// Células: x = distância à divisa (0 na divisa), y = sorteio da célula, e o
// gradiente da distância em `grad`.
vec2 surface_cells(vec3 p, out vec3 grad) {
    vec3 c = floor(p), f = p - c;
    float d1 = 8.0, d2 = 8.0;
    vec3 v1 = vec3(0.0), v2 = vec3(0.0), id = vec3(0.0);
    for (int k = 0; k < 27; ++k) {
        vec3 o = vec3(float(k % 3), float((k / 3) % 3), float(k / 9)) - 1.0;
        vec3 v = o + 0.15 + 0.7 * surface_hash3(c + o) - f;
        float d = dot(v, v);
        if (d < d1) { d2 = d1; v2 = v1; d1 = d; v1 = v; id = c + o; }
        else if (d < d2) { d2 = d; v2 = v; }
    }
    d1 = sqrt(max(d1, 1e-8));
    d2 = sqrt(max(d2, 1e-8));
    grad = v1 / d1 - v2 / d2;
    return vec2(d2 - d1, surface_hash(id + 7.7));
}

// Trama de um pano visto por um eixo: fios que passam por cima e por baixo.
vec3 surface_weave(vec2 q) {
    vec2 cell = floor(q), f = q - cell;
    bool over = mod(cell.x + cell.y, 2.0) < 0.5;
    vec2 across = 6.2831853 * (f - 0.5);
    // O fio de cima é um arco na própria largura e mergulha nas pontas.
    float round_ = over ? cos(0.5 * across.x) : cos(0.5 * across.y);
    float dip = over ? cos(0.35 * across.y) : cos(0.35 * across.x);
    vec2 slope = over ? vec2(-3.1415927 * sin(0.5 * across.x) * dip, -2.1991149 * sin(0.35 * across.y) * round_)
                      : vec2(-2.1991149 * sin(0.35 * across.x) * round_, -3.1415927 * sin(0.5 * across.y) * dip);
    return vec3(round_ * dip, slope);
}

struct Surface {
    vec3 color;
    float metallic, roughness, coat;
    vec3 slope;   // gradiente da altura no espaço de `p`
};

// Os desenhos dividem as mesmas chamadas de ruído (uma dobra larga e até três
// camadas): o shader fica pequeno e compila rápido no celular.
void surface_pattern(int id, vec3 p, float footprint, vec3 axis, float amount, vec3 second, inout Surface s) {
    float warpFreq = 1.4;
    int octaves = 3;
    if (id == SURFACE_CONCRETE) { warpFreq = 1.7; octaves = 4; }
    else if (id == SURFACE_FABRIC) warpFreq = 6.0;
    else if (id == SURFACE_RIPPLES || id == SURFACE_GRAIN) warpFreq = 3.2;
    else if (id == SURFACE_SKIN) warpFreq = 2.4;
    vec3 stretch = id == SURFACE_WOOD ? vec3(0.35, 1.1, 1.1) : vec3(1.0);
    vec4 warp = surface_fbm(p * stretch * warpFreq, octaves, footprint * warpFreq);

    vec3 freq[3] = vec3[3](vec3(0.0), vec3(0.0), vec3(0.0));
    vec3 shift[3] = vec3[3](vec3(0.0), vec3(9.0), vec3(4.0));
    int layers = 0;
    if (id == SURFACE_WOOD) { freq[0] = vec3(2.5, 70.0, 70.0); layers = 1; }
    else if (id == SURFACE_MARBLE) {
        freq[0] = vec3(1.1); freq[1] = vec3(3.1); freq[2] = vec3(2.3);
        shift[0] = warp.yzw * 0.14 + warp.x * 1.5; shift[1] += warp.x * 2.6; shift[2] += warp.x * 1.9;
        layers = 3;
    } else if (id == SURFACE_CONCRETE) { freq[0] = vec3(24.0); freq[1] = vec3(95.0); shift[0] = warp.yzw * 0.45; layers = 2; }
    else if (id == SURFACE_ICE) {
        freq[0] = vec3(2.6); freq[1] = vec3(7.0); freq[2] = vec3(15.0);
        shift[0] = vec3(warp.x * 2.2); shift[2] += warp.x * 3.0;
        layers = 3;
    } else if (id == SURFACE_GRAIN) { freq[0] = vec3(120.0); layers = 1; }
    vec4 n[3] = vec4[3](vec4(0.0), vec4(0.0), vec4(0.0));
    for (int k = 0; k < 3; ++k) {
        if (k >= layers) break;
        float fade = surface_fade(footprint * freq[k].z);
        if (fade > 0.0) n[k] = surface_noise(p * freq[k] + shift[k]) * fade;
    }

    if (id == SURFACE_WOOD) {
        vec2 trunk = p.yz + vec2(0.9, 1.7) + warp.yz * 0.05;
        float ring = fract(length(trunk) * 7.0 + warp.x * 2.2);
        float late = smoothstep(0.15, 0.8, ring) * (1.0 - smoothstep(0.86, 1.0, ring)) * surface_fade(footprint * 7.0);
        s.color = mix(s.color, second, amount * clamp(late * 0.8 + n[0].x * 0.45 + 0.1, 0.0, 1.0));
        s.roughness += amount * (0.12 * n[0].x - 0.08 * late);
        s.slope += amount * 0.0016 * n[0].yzw * freq[0];
    } else if (id == SURFACE_MARBLE) {
        float wide = exp(-abs(n[0].x) * 22.0), fine = exp(-abs(n[1].x) * 42.0) + exp(-abs(n[2].x) * 60.0);
        s.color = mix(s.color, second, amount * clamp(wide * (0.55 + warp.x * 1.4) + 0.6 * fine * (0.5 + warp.x * 1.6)
                                                      + 0.15 * (warp.x + 0.3), 0.0, 1.0));
        s.roughness += amount * 0.05 * wide;
    } else if (id == SURFACE_CONCRETE) {
        float hole = smoothstep(0.24, 0.38, n[0].x);
        s.color = mix(s.color, second, amount * clamp(0.35 + warp.x * 1.5, 0.0, 1.0))
                * (1.0 + amount * (n[1].x * 0.22 - hole * 0.45));
        s.roughness += amount * 0.16 * warp.x;
        s.slope += amount * (0.07 * n[1].yzw - hole * 0.25 * n[0].yzw);
    } else if (id == SURFACE_LEATHER || id == SURFACE_SKIN) {
        bool skin = id == SURFACE_SKIN;
        float cells = skin ? 46.0 : 17.0;
        float fade = surface_fade(footprint * cells);
        s.color = mix(s.color, second, amount * clamp((skin ? 0.35 : 0.25) + warp.x * 1.3, 0.0, 1.0));
        if (fade > 0.0) {
            vec3 g;
            // A divisa torta (o ruído desloca as células): pele, não vidro moído.
            vec2 cell = surface_cells(p * cells + warp.yzw * 0.6, g);
            float edge = 1.0 - smoothstep(0.0, 0.34, cell.x);
            s.color *= 1.0 - amount * fade * edge * (skin ? 0.10 : 0.38);
            s.roughness += amount * fade * (edge * 0.16 + (cell.y - 0.5) * 0.10);
            s.slope += amount * fade * (skin ? 0.16 : 0.42) * g * smoothstep(0.42, 0.04, cell.x);
        }
    } else if (id == SURFACE_FABRIC) {
        float threads = 34.0;
        float fade = surface_fade(footprint * threads);
        s.color = mix(s.color, second, amount * clamp(0.2 + warp.x * 0.6, 0.0, 1.0));
        if (fade > 0.0) {
            // A trama pelo eixo que a face mais olha.
            bool byX = axis.x > max(axis.y, axis.z), byY = !byX && axis.y > axis.z;
            vec3 w = surface_weave((byX ? p.yz : byY ? p.xz : p.xy) * threads);
            s.color *= 1.0 + amount * fade * (w.x - 0.62) * 0.75;
            s.slope += amount * fade * 0.16 * (byX ? vec3(0.0, w.yz) : byY ? vec3(w.y, 0.0, w.z) : vec3(w.yz, 0.0));
        }
    } else if (id == SURFACE_FLAKES) {
        // Flocos metálicos sob o verniz: cada um com a própria inclinação.
        float fade = surface_fade(footprint * 110.0);
        vec3 flake = vec3(0.5), g;
        if (fade > 0.0) flake = fract(surface_cells(p * 150.0, g).y * vec3(1.0, 57.31, 113.73));
        s.roughness += amount * 0.12 * (1.0 - fade);
        s.slope += amount * fade * 0.55 * (flake - 0.5);
        s.color *= 1.0 + amount * fade * (flake.x - 0.5) * 0.5;
        s.color = mix(s.color, second, amount * 0.35 * flake.y * fade);
    } else if (id == SURFACE_ICE) {
        float line = clamp(exp(-abs(n[0].x) * 60.0) + 0.6 * exp(-abs(n[1].x) * 50.0) * smoothstep(-0.1, 0.2, warp.x), 0.0, 1.0);
        s.color = mix(s.color, second, amount * line);
        s.roughness += amount * (0.35 * line + 0.10 * (n[2].x + 0.2));
        s.slope += amount * (0.16 * warp.yzw + 0.08 * n[1].yzw);
    } else if (id == SURFACE_RIPPLES) {
        s.slope += amount * 0.26 * warp.yzw;
    } else if (id == SURFACE_GRAIN) {
        s.color *= 1.0 + amount * 0.10 * warp.x;
        s.roughness += amount * (0.10 * warp.x + 0.06 * n[0].x);
        s.slope += amount * 0.26 * n[0].yzw;
    }
}

// Riscos finos em direções sorteadas: linhas de ruído muito esticado.
vec3 surface_scratches(vec2 q, float footprint) {
    vec3 sum = vec3(0.0);
    float fade = surface_fade(footprint * 70.0);
    if (fade <= 0.0) return sum;
    for (int k = 0; k < 3; ++k) {
        float a = 0.6 + float(k) * 2.1;
        vec2 d = vec2(cos(a), sin(a));
        vec2 r = vec2(dot(q, d), dot(q, vec2(-d.y, d.x)));
        // Curva leve: risco de verdade não é régua.
        r.y += 0.05 * sin(r.x * 1.7 + float(k) * 2.0);
        vec4 n = surface_noise(vec3(r * vec2(1.3, 46.0), float(k) * 5.7));
        float gate = smoothstep(0.02, 0.22, surface_noise(vec3(r * vec2(0.9, 3.0), float(k) * 3.1 + 40.0)).x);
        float line = smoothstep(0.20, 0.42, n.x) * gate;
        sum.x = max(sum.x, line);
        sum.yz += line * sign(n.z) * vec2(-d.y, d.x);
    }
    return sum * fade;
}

// Impressões digitais: ovais espalhadas com sulcos em volta de um centro.
float surface_prints(vec2 q, float footprint, float swirl) {
    vec2 cell = floor(q);
    vec3 r = surface_hash3(vec3(cell, 3.0));
    if (r.z > 0.55) return 0.0;
    vec2 d = q - cell - 0.5 - (r.xy - 0.5) * 0.35;
    float a = r.x * 6.2831853;
    d = vec2(cos(a) * d.x + sin(a) * d.y, -sin(a) * d.x + cos(a) * d.y);
    float oval = length(d * vec2(1.35, 1.0));
    float mask = 1.0 - smoothstep(0.16, 0.30, oval);
    float ridges = 0.5 + 0.5 * sin(length(d + vec2(0.0, 0.08)) * 150.0 + swirl * 9.0);
    return mask * mix(0.55, ridges, surface_fade(footprint * 26.0)) * (0.75 + swirl);
}

// As imperfeições por cima de tudo. `up` = o quanto a face olha para cima,
// `cavity` = 1 − oclusão, `bend` = curvatura convexa (>0) na escala do objeto.
void surface_wear(vec4 wear, vec3 q, float footprint, vec3 axis, float up, float cavity, float bend, inout Surface s) {
    vec2 flat_ = axis.x > max(axis.y, axis.z) ? q.yz : axis.y > axis.z ? q.xz : q.xy;
    vec4 soft = surface_fbm(q * 3.4 + 5.0, 4, footprint * 3.4);
    if (wear.w > 0.0) {
        float worn = wear.w * smoothstep(0.35, 0.75, bend * (0.55 + 0.6 * wear.w) + soft.x * 1.1);
        bool metal = s.metallic > 0.5;
        s.color = mix(s.color, metal ? mix(s.color, vec3(0.92), 0.45) : mix(s.color, vec3(0.62, 0.60, 0.57), 0.6), worn);
        s.roughness = mix(s.roughness, metal ? s.roughness * 0.65 : max(s.roughness, 0.55), worn);
        s.coat *= 1.0 - worn;
    }
    if (wear.x > 0.0) {
        vec3 lines = surface_scratches(flat_ * 1.3, footprint * 1.3) * wear.x;
        s.roughness = mix(s.roughness, max(s.roughness, 0.38), clamp(lines.x, 0.0, 1.0));
        s.color = mix(s.color, s.color * 1.25 + 0.03, lines.x * 0.5);
        vec2 t = lines.yz * 0.35;
        s.slope += axis.x > max(axis.y, axis.z) ? vec3(0.0, t) : axis.y > axis.z ? vec3(t.x, 0.0, t.y) : vec3(t, 0.0);
    }
    if (wear.z > 0.0) {
        float print_ = clamp(surface_prints(flat_ * 1.6, footprint * 1.6, soft.x) * wear.z, 0.0, 1.0);
        s.roughness = mix(s.roughness, max(s.roughness, 0.42), print_ * 0.75);
        s.coat *= 1.0 - 0.35 * print_;
    }
    if (wear.y > 0.0) {
        float speck = surface_noise(q * 70.0).x * surface_fade(footprint * 70.0);
        float settle = smoothstep(-0.15, 0.95, up) * 0.85 + cavity * 0.9 + 0.12;
        float dust = clamp(wear.y * settle * (0.75 + soft.x * 1.6 + speck * 0.5), 0.0, 0.92);
        s.color = mix(s.color, vec3(0.42, 0.39, 0.35), dust);
        s.roughness = mix(s.roughness, 0.95, dust);
        s.metallic *= 1.0 - dust;
        s.coat *= 1.0 - dust;
    }
}

// Normal perturbada pelo gradiente `slope` da altura no espaço de `p`.
vec3 surface_bump(vec3 N, vec3 slope, vec3 px, vec3 py) {
    vec3 dx = dFdx(v_world), dy = dFdy(v_world);
    float ratio = sqrt((dot(dx, dx) + dot(dy, dy)) / max(dot(px, px) + dot(py, py), 1e-20));
    vec3 r1 = cross(dy, N), r2 = cross(N, dx);
    float det = dot(dx, r1);
    vec3 g = (det < 0.0 ? -1.0 : 1.0) * ratio * (dot(slope, px) * r1 + dot(slope, py) * r2);
    vec3 b = abs(det) * N - g;
    return dot(b, b) > 1e-30 ? normalize(b) : N;
}

#endif
