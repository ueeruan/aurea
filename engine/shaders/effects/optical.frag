#version 450
#include "../common/bindings.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 uvMap; vec4 texel; vec4 p0; vec4 p1; vec4 p2; vec4 p3; vec4 color;
} p;
vec4 atPoint(vec2 point) {
    vec2 uv = (point - p.p2.xy) / p.p2.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);
    return texture(u_tex0, uv);
}
void main() {
    // A measured cut can read an earlier effect whose image occupies only
    // part of the frame. Ordinary layer effects retain their existing region.
    bool cutLens = p.p1.x == 2.0 && p.p3.z > 0.0;
    vec2 plateUV = cutLens ? v_uv * p.uvMap.xy + p.uvMap.zw : v_uv;
    vec2 point = p.p2.xy + plateUV * p.p2.zw;
    vec2 delta = point - p.p0.xy;
    float radius = length(delta);
    int mode = int(p.p1.x + 0.5);
    if (mode == 3) {
        // Fit the measured animated ring's refraction on coordinate ramps,
        // without allocating a surface texture or re-rendering the plate.
        const vec2 surface = v_uv * p.p3.xy;
        const vec2 offset = surface - p.p0.xy;
        const float r = length(offset);
        const vec3 width = vec3(p.p1.y * 0.2396, p.p0.w * 0.6386, p.p3.z * 0.0004662 * p.p3.y);
        const float sigma = sqrt(max(dot(width, width), 1.0));
        const float x = (r - max(p.p0.z - 0.005548 * p.p3.y, 0.0)) / sigma;
        const float gradient = x * exp(-0.5 * x * x);
        const float strength = 6.412 * p.p3.y * p.p1.z * p.p1.z * (1.0 - 1.0 / p.p1.w)
            / (1.0 + 20.0 * sigma / p.p3.y);
        const vec2 samplePos = surface + (offset / max(r, 1e-4)) * (gradient * strength);
        const vec2 uv = (samplePos - p.p2.xy) / p.p2.zw;
        o_color = texture(u_tex0, uv);
    } else if (mode == 0) {
        // Analytic light and lens ghosts: fixed work per pixel, no history buffer.
        float unit = max(min(p.p3.x, p.p3.y) * p.p0.w / 100.0, 1.0);
        vec2 q = delta / unit;
        float r = length(q);
        float core = .004 / (r*r + .0008);
        float ring = (r - .18) / .016;   // negativo dentro do anel: sem pow()
        float halo = exp(-ring * ring) * .1;
        float streak = exp(-abs(q.y)*350.0) * exp(-abs(q.x)*5.0) * .5;
        vec3 light = p.color.rgb * (core + halo + streak);
        vec2 axis = p.p3.xy * .5 - p.p0.xy;
        for (int i = 0; i < 6; ++i) {
            float t = .4 + float(i)*.32;
            float gr = length((point - (p.p0.xy + axis*t)) / unit);
            float sz = .022 + float(i)*.006;
            float ghost = (1.0 - smoothstep(sz*.7, sz, gr)) * .07;
            vec3 tint = i % 2 == 0 ? vec3(.3,.65,1.0) : vec3(1.0,.4,.2);
            light += tint * ghost * p.p1.y / 100.0;
        }
        light *= p.p0.z / 100.0;
        // A saída pode ser maior que a entrada (o clarão passa da caixa da layer):
        // a imagem é lida pelo uvMap; fora dela, borda transparente.
        vec4 base = texture(u_tex0, v_uv * p.uvMap.xy + p.uvMap.zw);
        float coverage = clamp(max(light.r, max(light.g, light.b)), 0.0, 1.0);
        o_color = vec4(base.rgb + light, base.a + coverage*(1.0-base.a));
    } else if (mode == 1) {
        float phase = radius / max(p.p0.w, 2.0) * 6.28318530718 - radians(p.p1.y);
        float decay = exp(-p.p1.z * radius / max(min(p.p3.x,p.p3.y),1.0));
        vec2 shift = radius > .001 ? delta/radius * sin(phase)*p.p0.z*decay : vec2(0.0);
        o_color = atPoint(point + shift);
        if (p.p1.w > 0.0 && radius > .001) {
            // Brilho (0.5.2): a inclinação do anel (derivada do deslocamento)
            // vira normal; especular de uma luz alta à esquerda, só nas cristas.
            float slope = cos(phase) * 6.28318530718 / max(p.p0.w, 2.0) * p.p0.z * decay;
            vec3 n = normalize(vec3(-delta/radius * slope, 1.0));
            float spec = pow(max(dot(n, normalize(vec3(-0.5, -0.8, 1.0))), 0.0), 48.0);
            o_color.rgb += vec3(spec * p.p1.w * o_color.a);
        }
    } else {
        if (cutLens) {
            // Orthographic lens model measured on the cut's original chart.
            // The focal distance follows the selected horizontal, vertical,
            // or diagonal field of view. The two modes are inverse projections.
            float focal = max(p.p3.z * 0.5, 1.0) / tan(radians(clamp(p.p0.z, .001, 179.9)) * 0.5);
            vec2 ray = delta;
            if (p.p1.y > .5 && p.p0.w > .5) {
                // The measured optimal-pixels mode fits the farthest canvas
                // corner before applying the same reverse projection.
                vec2 corner = max(abs(p.p0.xy), abs(p.p3.xy - p.p0.xy));
                ray *= sqrt(1.0 + dot(corner, corner) / (focal * focal));
            }
            float d2 = dot(ray, ray) / (focal * focal);
            float denominator = 1.0 + (p.p0.w > .5 ? d2 : -d2);
            o_color = denominator > 1e-8 ? atPoint(p.p0.xy + ray * inversesqrt(denominator)) : vec4(0.0);
            return;
        }
        // Radial equidistant/rectilinear mapping. Reverse applies its inverse.
        float halfDiameter = max(p.p3.x*.5, 1.0);
        float r = radius/halfDiameter;
        float theta = radians(clamp(p.p0.z, .001, 160.0))*.5;
        float mapped;
        if (p.p0.w > .5) {
            // Outside the finite rectilinear projection is transparent.
            if (r*theta >= 1.5707) { o_color = vec4(0.0); return; }
            mapped = tan(r*theta)/tan(theta);
        } else mapped = atan(r*tan(theta))/theta;
        o_color = atPoint(p.p0.xy + delta*(radius > .001 ? mapped/max(r,.00001) : 1.0));
    }
}
