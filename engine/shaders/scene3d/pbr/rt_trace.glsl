// =============================================================================
//  Aurea / shaders / scene3d / pbr / rt_trace.glsl
//
//  O traçado de raios por software (reflexo, luz que rebate, emissivos). Mora
//  aqui porque dois shaders usam: o corpo do PBR e o passe da luz rebatida em
//  meia resolução (post/rt_gi.frag). Quem inclui declara `t_probe`. AUREA_ADV = traçado 2: o raio que escapa para o céu lê o céu
//  na direção DELE (o céu está no infinito), não na parede da caixa.
// =============================================================================
// =============================================================================
// 1.2.0 F2 - TRAÇADO DE RAIOS POR SOFTWARE contra a sonda dinâmica.
//
// A sonda (SceneRenderer, passes "3d-rt-*"): 6 faces de cubo com a convenção
// de local_face, num atlas 3x2 por nível; os níveis empilhados (o nível k
// começa em v = 1 - 2^-k, faces de F*2^-k px). rgb = radiância linear (antes
// da exposição do grupo), a = distância do texel ao centro (céu = 65000). O
// raio marcha no mundo e compara a distância do ponto ao centro com a
// guardada na direção dele: passou para trás de uma superfície = acerto.
// Aproximação: a sonda só vê o que é visível do centro dela.
// =============================================================================
// uv no atlas: região com origem `origin`, faces de `cellSize` (uv) e `px` texels.
// As mesmas faces e eixos de local_face, com os componentes de d lidos direto:
// isto roda a cada passo de cada raio, e a base genérica (F, R, U) custava caro.
vec2 rt_atlas_uv(vec3 d, vec2 origin, vec2 cellSize, float px) {
    vec3 a = abs(d);
    vec2 cell, st;
    float z;
    if (a.x >= a.y && a.x >= a.z) {
        bool front = d.x >= 0.0;
        z = a.x; st = vec2(front ? -d.z : d.z, d.y); cell = vec2(front ? 0.0 : 1.0, 0.0);
    } else if (a.y >= a.z) {
        bool front = d.y >= 0.0;
        z = a.y; st = vec2(d.x, front ? -d.z : d.z); cell = front ? vec2(2.0, 0.0) : vec2(0.0, 1.0);
    } else {
        bool front = d.z >= 0.0;
        z = a.z; st = vec2(front ? d.x : -d.x, d.y); cell = vec2(front ? 1.0 : 2.0, 1.0);
    }
    st = clamp(st / max(z, 1e-6) * 0.5 + 0.5, vec2(0.5 / px), vec2(1.0 - 0.5 / px));
    return origin + (cell + st) * cellSize;
}

vec4 rt_fetch(vec3 d, float level) {
    float scale = exp2(-level);
    return textureLod(t_probe, rt_atlas_uv(d, vec2(0.0, 1.0 - scale), vec2(1.0 / 3.0, 0.25) * scale,
                                           max(u.rtBoxMax.w * scale, 1.0)), 0.0);
}

// Radiância com desfoque contínuo (mistura dos dois níveis vizinhos).
vec3 rt_radiance(vec3 d, float lod) {
    float top = max(u.rtBoxMin.w - 1.0, 0.0);
    lod = clamp(lod, 0.0, top);
    float l0 = floor(lod);
    vec3 a = rt_fetch(d, l0).rgb;
    if (lod - l0 < 1e-3) return a;
    return mix(a, rt_fetch(d, min(l0 + 1.0, top)).rgb, lod - l0);
}

// Rugosidade → nível de desfoque da sonda (o mapeamento de sempre).
float rt_lod(float roughness) {
    float r = clamp(roughness, 0.0, 1.0);
    return max(u.rtBoxMin.w - 1.0, 0.0) * r * (1.7 - 0.7 * r);
}

// Irradiância do CÉU estático (a mesma E/pi do pbr.frag), região (0,5; 0,5).
vec3 rt_sky_irradiance(vec3 d) {
    return textureLod(t_probe, rt_atlas_uv(d, vec2(0.5), vec2(1.0 / 12.0, 1.0 / 16.0),
                                           max(u.rtBoxMax.w * 0.25, 1.0)), 0.0).rgb;
}

// Distância até a parede da caixa da cena, de P (dentro dela) na direção d.
float rt_exit(vec3 P, vec3 d) {
    vec3 safe = mix(d, vec3(1e-6), lessThan(abs(d), vec3(1e-6)));
    vec3 t1 = (u.rtBoxMin.xyz - P) / safe, t2 = (u.rtBoxMax.xyz - P) / safe;
    vec3 far_ = max(t1, t2);
    return min(min(far_.x, far_.y), far_.z);
}

// O RAIO: marcha de P ao longo de d (passos que crescem) contra a distância
// guardada no nível `depthLevel`; no acerto, bisseções e a cor do ponto no
// desfoque `lod`. Sem acerto até a parede: a cor da sonda nessa direção a
// partir do centro (projeção na caixa - o céu e o que está longe).
//
// 1.2.4 (item 7, "reflexo com linhas"): f = distância do ponto ao centro −
// distância guardada (< 0 na frente do que a sonda vê, > 0 atrás). A regra de
// sempre só aceita o ponto LOGO atrás (espessura de 1,5 passo ou 4%); numa
// superfície que a sonda vê de lado (chão rasante, face de cubo quase
// paralela) o primeiro ponto atrás passa da espessura numa linha da tela e não
// passa na vizinha: faixas alternadas de acerto e de céu. Agora, quando o raio
// CRUZA (f < 0 e depois f ≥ 0) sem salto grande na distância guardada, as
// bisseções acham o cruzamento: superfície contínua = o resto encolhe com as
// bisseções e vale como acerto; borda de objeto (o raio passa por trás) = o
// resto não encolhe e a marcha segue. `refine` limita essas tentativas
// (custo com teto: no máximo 4 leituras a mais por tentativa).
vec3 rt_trace_hit(vec3 P, vec3 d, int steps, float depthLevel, float lod, int refine, out bool hit) {
    hit = false;
    vec3 C = u.rtProbe.xyz;
    float tExit = rt_exit(P, d);
    if (!(tExit > 0.0)) return rt_radiance(d, lod);
    // 1.2.4: o começo e os passos medidos pela distância até a SONDA (o erro
    // dela cresce com a distância), não pela caixa da cena. A caixa inclui o
    // chão inteiro: num chão grande 1% dela passava de 50 px, o primeiro ponto
    // já caía DENTRO do objeto em pé no chão e os passos pulavam o objeto -
    // o reflexo sumia no contato e saía cortado pela metade.
    // O nível grosso (luz que rebate: nível 2, distância MÍNIMA dos vizinhos)
    // engorda os objetos e a linha do horizonte em texels: o começo fica fora
    // dessa margem (1,5 texel do nível visto do centro), com o teto de antes.
    float z0 = max(length(P - C), 1.0);
    float texelAngle = 1.5708 / max(u.rtBoxMax.w * exp2(-depthLevel), 1.0);
    float t0 = min(0.01 * length(u.rtBoxMax.xyz - u.rtBoxMin.xyz), max(0.004, 1.5 * texelAngle) * z0);
    if (tExit <= t0) return rt_radiance(P + d * tExit - C, lod);
    // Passo projetivo: a direção vista do centro varre a sonda por igual (perto
    // do centro, passos curtos; longe, longos), nunca mais largo que o
    // quadrático de antes.
    float proj = z0 / max(length(P + d * tExit - C), 1.0);
    vec3 v = P + d * t0 - C;
    float prevT = t0;
    float prevStored = rt_fetch(v, depthLevel).a;
    float prevF = length(v) - prevStored;
    float a = 0.0, b = -1.0;
    bool refined = false;
    int tries = 0;
    // O começo já logo atrás de uma superfície: o raio nasce encostado nela
    // (o chão junto ao pé do objeto) - acerto ali mesmo, sem a faixa escura
    // entre o objeto e o reflexo dele.
    // Só no nível nítido: no grosso a distância engordada daria acerto falso.
    if (depthLevel < 0.5 && prevF >= 0.0 && prevF < 0.04 * prevStored) { a = t0; b = t0; refined = true; }
    for (int i = 1; i <= 32; ++i) {
        if (i > steps || b >= 0.0) break;
        float s = float(i) / float(steps);
        float t = t0 + (tExit - t0) * min(s * s, proj * s / (1.0 - s + proj * s));
        v = P + d * t - C;
        float stored = rt_fetch(v, depthLevel).a;
        float f = length(v) - stored;
        if (f >= 0.0) {
            // Logo atrás de uma superfície vista da sonda = acerto (a regra de sempre).
            if (f < max(1.5 * (t - prevT), 0.04 * stored)) { a = prevT; b = t; break; }
            // Cruzou uma superfície vista de lado entre as duas amostras?
            if (prevF < 0.0 && tries < refine && prevStored < 2.0 * stored) {
                ++tries;
                float lo = prevT, hi = t, fHi = f;
                for (int k = 0; k < 4; ++k) {
                    float m = 0.5 * (lo + hi);
                    vec3 w = P + d * m - C;
                    float fm = length(w) - rt_fetch(w, depthLevel).a;
                    if (fm >= 0.0) { hi = m; fHi = fm; } else lo = m;
                }
                if (fHi < max(0.25 * (f - prevF), 0.04 * stored)) { a = lo; b = hi; refined = true; break; }
            }
            // Muito atrás = o raio passou por trás de outro objeto (ali a sonda não vê): segue.
        }
        prevT = t;
        prevStored = stored;
        prevF = f;
    }
    if (b < 0.0) {
#ifdef AUREA_ADV
        if (rt_fetch(d, depthLevel).a > 60000.0) return rt_radiance(d, lod);
#endif
        return rt_radiance(P + d * tExit - C, lod);
    }
    if (!refined) {
        for (int k = 0; k < 4; ++k) {
            float m = 0.5 * (a + b);
            vec3 w = P + d * m - C;
            if (length(w) >= rt_fetch(w, depthLevel).a) b = m; else a = m;
        }
    }
    hit = true;
    return rt_radiance(P + d * b - C, lod);
}

vec3 rt_trace(vec3 P, vec3 d, int steps, float depthLevel, float lod) {
    bool hit;
    return rt_trace_hit(P, d, steps, depthLevel, lod, 2, hit);
}

// A LUZ QUE REBATE (GI de 1 rebatimento): média com peso do cosseno de raios
// em volta da normal. O raio que acerta uma superfície traz a cor dela (nível
// mais desfocado da sonda); o que escapa para o céu vale a irradiância do céu
// estático (`sky`, a média certa do cosseno) — céu aberto = o mesmo de sem
// traçado, sem o ruído de poucas direções. Parede vermelha perto do chão =
// raios que acertam vermelho = chão avermelhado; teto/objeto em cima = oclusão.
vec3 rt_diffuse(vec3 P, vec3 N, vec3 sky) {
    int dirs = int(u.rtParams.z + 0.5);
    int steps = int(u.rtParams.w + 0.5);
    float top = max(u.rtBoxMin.w - 1.0, 0.0);
    float depthLevel = min(2.0, top);
    vec3 T = normalize(abs(N.y) < 0.9 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    bool hit;
    vec3 c = rt_trace_hit(P, N, steps, depthLevel, top, 1, hit);
    vec3 sum = hit ? c : sky;
    float weight = 1.0;
    for (int i = 0; i < 8; ++i) {
        if (i >= dirs - 1) break;
        float angle = 6.2831853 * float(i) / float(max(dirs - 1, 1));
        vec3 d = normalize(N + 0.9 * (cos(angle) * T + sin(angle) * B));
        float w = dot(d, N);
        c = rt_trace_hit(P, d, steps, depthLevel, top, 1, hit);
        sum += (hit ? c : sky) * w;
        weight += w;
    }
    return sum / weight;
}

// EMISSIVOS como luzes de área esféricas (sem sombra): a irradiância de uma
// esfera de raio r e radiância L a uma distância d é E/pi = L (r/d)^2 cos. A
// superfície do próprio emissivo (dentro do raio) não recebe a si mesma.
vec3 rt_emitters(vec3 P, vec3 N) {
    vec3 sum = vec3(0.0);
    int count = int(u.rtParams3.x + 0.5);
    for (int i = 0; i < 4; ++i) {
        if (i >= count) break;
        vec3 d = u.rtEmitPos[i].xyz - P;
        float r = max(u.rtEmitPos[i].w, 1e-3);
        float d2 = dot(d, d);
        float dist = sqrt(d2);
        float outside = clamp((dist - r) / r, 0.0, 1.0);
        float cosT = clamp(dot(N, d / max(dist, 1e-4)), 0.0, 1.0);
        sum += u.rtEmitColor[i].rgb * (r * r / (d2 + r * r)) * cosT * outside;
    }
    return sum;
}
