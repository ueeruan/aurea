#version 450

#include "../common/bindings.glsl"
#include "common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_baseColor;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_normal;
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_roughness;
layout(set = 0, binding = AUREA_TEX5) uniform sampler2D u_specular;
layout(set = 0, binding = AUREA_TEX6) uniform sampler2D u_depth;
layout(set = 0, binding = AUREA_TEX7) uniform sampler2D u_alpha;
layout(set = 0, binding = AUREA_TEX8) uniform sampler2D u_metallic;
layout(set = 0, binding = AUREA_TEX9) uniform sampler2D u_materialEstimate;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 uvMap;
    vec4 depthSteps; // deslocamento para amostrar em cada eixo do mapa
    vec4 p0; // direção da luz xyz e intensidade
    vec4 p1; // mistura, preenchimento, ganho de exposição, contraste
    vec4 p2; // região em pixels da camada
    vec4 p3; // inverso do tamanho da camada xy, ganho do relevo e curvatura
    vec4 color; // cor linear da luz principal e normalização do preenchimento
    vec4 fillColor; // cor linear do preenchimento e saturação
    vec4 depthTransform; // linhas do mapa pixel de camada → UV da profundidade
    vec4 depthOffset; // deslocamento em UV, disponibilidade do mapa, difusão
    vec4 material; // roughness, specular level, metallic, estimated de-lighting
    vec4 lightGeometry; // output (AreaLightOutput), light type, distance, near-range offset
    vec4 vfxMaps; // pass presence bitmask, inverted depth, local estimate enabled
    vec4 rimLight; // direction and intensity
    vec4 rimColor; // linear RGB and softness
    vec4 sideLight;
    vec4 sideColor;
} p;

const uint kVfxBase = 1u << 0;
const uint kVfxNormal = 1u << 1;
const uint kVfxRoughness = 1u << 2;
const uint kVfxSpecular = 1u << 3;
const uint kVfxDepth = 1u << 4;
const uint kVfxAlpha = 1u << 5;
const uint kVfxMetallic = 1u << 6;

bool inside_source(vec2 uv) {
    return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
}

float vfx_scalar(vec4 pixel) {
    // Ordinary SDR stills and video are linearized at import. Data maps
    // represent scalars in the original sample codes, even through sRGB I/O.
    return aurea_linear_to_srgb(unpremultiply(pixel).r);
}

float vfx_nearness(vec2 uv) {
    const float depth = vfx_scalar(texture(u_depth, uv));
    return p.vfxMaps.y > 0.5 ? 1.0 - depth : depth;
}

vec2 depth_uv(vec2 point) {
    return clamp(vec2(dot(p.depthTransform.xy, point), dot(p.depthTransform.zw, point)) + p.depthOffset.xy,
                 vec2(0.0), vec2(1.0));
}

vec2 depth_slope(vec2 uv) {
    const vec2 dx = p.depthSteps.xy;
    const vec2 dy = p.depthSteps.zw;
    const float left = texture(u_tex1, uv - dx).r;
    const float right = texture(u_tex1, uv + dx).r;
    const float top = texture(u_tex1, uv - dy).r;
    const float bottom = texture(u_tex1, uv + dy).r;
    // O limite retém relevo sem contornos brilhantes nos saltos de profundidade.
    return clamp(vec2(left - right, top - bottom) * p.p3.z, vec2(-0.8), vec2(0.8));
}

vec4 legacy_lighting(vec4 source, vec2 point) {
    vec3 gain = vec3(p.p1.z);
    if (p.p0.w > 0.0 || p.p1.y > 0.0) {
        const float softness = p.depthOffset.w;
        const vec2 radial = clamp(2.0 * point * p.p3.xy - 1.0, vec2(-1.0), vec2(1.0));
        vec2 slope = radial * p.p3.w;
        if (p.depthOffset.z > 0.5) slope += depth_slope(depth_uv(point));
        const vec3 normal = normalize(vec3(slope, 1.0));
        const float key = smoothstep(mix(0.50, 0.10, softness), mix(0.88, 1.0, softness), dot(normal, p.p0.xyz));
        const vec3 fillDir = vec3(-p.p0.xy, 0.85) * p.color.w;
        const float fill = smoothstep(0.10, 1.0, dot(normal, fillDir));
        const float base = 1.0 - 0.28 * min(p.p0.w, 1.0);
        gain *= vec3(base) + p.color.rgb * (p.p0.w * key * 0.92)
                           + p.fillColor.rgb * (p.p1.y * (0.10 + fill * 0.55));
    }

    // A cor segue o espaço linear pré-multiplicado. O pivô também recebe o
    // alfa da fonte e os pixels transparentes permanecem intactos.
    vec3 lit = source.rgb * gain;
    lit = mix(vec3(aurea_luma(lit)), lit, p.fillColor.w);
    lit = max(mix(vec3(0.18 * source.a), lit, p.p1.w), vec3(0.0));
    return vec4(mix(source.rgb, lit, p.p1.x), source.a);
}

// Stable single-view estimate. It reduces broad baked shading with a frontal
// diffuse prior while retaining the hue and fine detail of the source.
vec3 estimated_base_color(vec3 original, vec3 normal) {
    const float diffuse = max(dot(normal, vec3(-0.29, -0.42, 0.86)), 0.0);
    const float gain = clamp(0.92 / (0.54 + 0.46 * diffuse), 0.8, 1.42);
    return original * mix(1.0, gain, p.material.w);
}

vec4 data_pass(vec3 value, float alpha) {
    // The compositor works in linear light. Encode data values as themselves
    // in an ordinary sRGB PNG after the compositor's transfer function.
    return vec4(aurea_srgb_to_linear(value) * alpha, alpha);
}

vec2 estimated_material(vec3 original) {
    // A bright near-neutral highlight is weak evidence for a smoother,
    // more reflective surface. Stay close to the user's material controls.
    const float hi = max(max(original.r, original.g), original.b);
    const float lo = min(min(original.r, original.g), original.b);
    const float neutral = 1.0 - smoothstep(0.05, 0.36, (hi - lo) / max(hi, 1e-4));
    const float evidence = neutral * smoothstep(0.48, 0.92, aurea_luma(original));
    return vec2(p.material.x * mix(1.0, 0.78, evidence),
                clamp(p.material.y * mix(1.0, 1.18, evidence), 0.0, 1.0));
}

float relative_depth(float raw) {
    const float inverseRange = p.p3.z * (1.5 + 3.0 * p.depthOffset.w) / 12.0;
    return (raw - p.lightGeometry.w) * inverseRange;
}

vec3 chromaticity(vec3 rgb) {
    return rgb / max(rgb.r + rgb.g + rgb.b, 1e-4);
}

vec4 estimate_intrinsics(vec4 source, vec2 point) {
    const vec4 defaults = vec4(1.0, p.material.xyz);
    if (source.a < 0.4) return defaults;
    const vec3 color = max(unpremultiply(source).rgb, vec3(0.0));
    const float level = aurea_luma(color);
    if (level < 0.008) return defaults;
    const vec3 chroma = chromaticity(color);
    const bool hasDepth = p.depthOffset.z > 0.5;
    const float centerDepth = hasDepth ? relative_depth(texture(u_tex1, depth_uv(point)).r) : 0.0;
    const float height = 1.0 / max(p.p3.y, 1e-9);
    float brighter = 0.0;
    float brighterWeight = 0.0;
    float diffuse = 0.0;
    float diffuseWeight = 0.0;
    const vec2 directions[4] = vec2[4](vec2(1,0), vec2(-1,0), vec2(0,1), vec2(0,-1));
    const float scales[3] = float[3](0.015, 0.042, 0.092);
    // Compare multiple distances to distinguish a shadow band from one
    // bright pixel. Depth and chromaticity stop unrelated colors bleeding.
    for (int r = 0; r < 3; ++r) {
        for (int i = 0; i < 4; ++i) {
            const vec2 nearPoint = point + directions[i] * (height * scales[r]);
            const vec2 uv = (nearPoint - p.p2.xy) / max(p.p2.zw, vec2(1));
            if (!inside_source(uv)) continue;
            const vec4 s = texture(u_tex0, uv * p.uvMap.xy + p.uvMap.zw);
            const vec3 rgb = max(unpremultiply(s).rgb, vec3(0.0));
            const float y = aurea_luma(rgb);
            if (s.a < 0.42 || y < level * 0.28) continue;
            const float distance = length(chromaticity(rgb) - chroma);
            const float depthDelta = hasDepth
                ? abs(relative_depth(texture(u_tex1, depth_uv(nearPoint)).r) - centerDepth) : 0.0;
            const float surface = (1.0 - smoothstep(0.045, 0.115, depthDelta)) * smoothstep(0.42, 0.92, s.a);
            const float confidence = (1.0 - smoothstep(0.055, 0.16, distance)) * surface;
            const float highlight = smoothstep(1.09, 1.58, y / level) * confidence;
            brighter += highlight * min(y / level, 2.1);
            brighterWeight += highlight;
            const float neighbor = (1.0 - smoothstep(0.10, 0.255, distance)) * surface;
            diffuse += neighbor * min(y, level);
            diffuseWeight += neighbor;
        }
    }
    const float support = smoothstep(0.55, 2.35, brighterWeight);
    const float paint = smoothstep(0.018, 0.10, level);
    const float gain = 1.0 + paint * support * clamp(brighter / max(brighterWeight, 1e-4) - 1.0, 0.0, 1.0);
    const float backdrop = diffuseWeight > 0.01 ? diffuse / diffuseWeight : level;
    const float peak = max(max(color.r, color.g), color.b);
    const float saturation = (peak - min(min(color.r, color.g), color.b)) / max(peak, 1e-4);
    const float excess = smoothstep(0.045, 0.32, level - backdrop) * smoothstep(1.0, 4.0, diffuseWeight);
    const float gloss = excess * (1.0 - smoothstep(0.09, 0.40, saturation));
    const float rough = clamp(p.material.x * (1.0 - 0.56 * gloss), 0.04, 1.0);
    const float specular = clamp(p.material.y + (1.0 - p.material.y) * (0.78 * gloss), 0.0, 1.0);
    // A colored peak is weak evidence for metal. Keep the default dielectric
    // in ordinary footage and cap the estimate to a small material bias.
    const float coloredPeak = excess * smoothstep(0.32, 0.64, saturation) * smoothstep(0.72, 0.98, peak);
    const float metal = p.material.z + (1.0 - p.material.z) * (0.22 * coloredPeak);
    return vec4(gain, rough, specular, metal);
}

vec2 surface_slope(vec2 uv, float center) {
    const vec2 before = vec2(relative_depth(texture(u_tex1, uv - p.depthSteps.xy).r),
                             relative_depth(texture(u_tex1, uv - p.depthSteps.zw).r));
    const vec2 after = vec2(relative_depth(texture(u_tex1, uv + p.depthSteps.xy).r),
                            relative_depth(texture(u_tex1, uv + p.depthSteps.zw).r));
    const vec2 back = center - before;
    const vec2 forward = after - center;
    // Missed depth at silhouettes is often a step between different
    // surfaces. It must not become a steep reflective bevel in either pass.
    const vec2 span = max(abs(back), abs(forward));
    const vec2 disagreement = abs(back - forward);
    const vec2 confidence = (1.0 - smoothstep(vec2(0.035), vec2(0.10), span))
                          * (1.0 - smoothstep(vec2(0.018), vec2(0.065), disagreement));
    const float depthGain = 12.0 / (1.5 + 3.0 * p.depthOffset.w);
    const float inverseAspect = p.p3.x / max(p.p3.y, 1e-9);
    return clamp((before - after) * depthGain * vec2(inverseAspect, 1.0) * confidence,
                 vec2(-0.7), vec2(0.7));
}

float depth_visibility(vec3 direction, vec2 point, float nearness, uint authoredMaps, float softness) {
    const bool authoredDepth = (authoredMaps & kVfxDepth) != 0u;
    if ((!authoredDepth && p.depthOffset.z < 0.5) || direction.z <= 0.0) return 1.0;
    const float height = 1.0 / max(p.p3.y, 1e-9);
    // Keep shadows local to plausible contacts. A large single-view depth
    // jump gives no information about where a cast shadow lands.
    const float margin = mix(0.018, 0.065, softness);
    float occlusion = 0.0;
    for (int i = 0; i < 2; ++i) {
        const float stepLength = 0.010 + 0.015 * float(i);
        const vec2 samplePoint = point + direction.xy * (height * stepLength);
        float blocker;
        if (authoredDepth) {
            const vec2 uv = samplePoint * p.p3.xy;
            if (!inside_source(uv)) continue;
            if ((authoredMaps & kVfxAlpha) != 0u && vfx_scalar(texture(u_alpha, uv)) < 0.5) continue;
            blocker = vfx_nearness(uv);
        } else {
            blocker = clamp(relative_depth(texture(u_tex1, depth_uv(samplePoint)).r), 0.0, 1.0);
        }
        const float gap = blocker - nearness;
        const float beyondRay = gap - direction.z * stepLength / 0.35;
        const float contact = smoothstep(margin, margin + 0.08, beyondRay)
                            * (1.0 - smoothstep(0.10, 0.24, gap));
        occlusion = max(occlusion, contact);
    }
    return 1.0 - occlusion * mix(0.36, 0.18, softness);
}

vec3 roll_off_highlights(vec3 lit, vec3 original) {
    const float peak = max(max(lit.r, lit.g), lit.b);
    // Follow the source white point so HDR highlights retain headroom.
    const float white = max(1.0, max(max(original.r, original.g), original.b));
    const float knee = 0.76 * white;
    if (peak <= knee) return lit;
    const float headroom = white - knee;
    const float excess = peak - knee;
    return lit * ((knee + headroom * excess / (excess + headroom)) / peak);
}

vec3 direct_light(vec3 albedo, vec3 material, vec3 normal, vec4 light, vec3 lightColor,
                  float attenuation, float minRoughness) {
    const float nDotL = max(dot(normal, light.xyz), 0.0);
    if (nDotL < 0.0001 || light.w <= 0.0) return vec3(0.0);

    // Gltf-style metallic/roughness BRDF (GGX, Smith and Schlick), with an
    // orthographic camera facing the reconstructed layer.
    const float pi = 3.14159265;
    const vec3 halfVector = normalize(light.xyz + vec3(0.0, 0.0, 1.001));
    const float nDotV = max(normal.z, 0.0001);
    const float nDotH = max(dot(normal, halfVector), 0.0);
    const float vDotH = max(halfVector.z, 0.0);
    const float roughness = max(material.x, minRoughness);
    const float squared = roughness * roughness;
    const float alphaSquared = squared * squared;
    const float d = nDotH * nDotH * (alphaSquared - 1.0) + 1.0;
    const float distribution = alphaSquared / max(pi * d * d, 1e-6);
    const float smithV = nDotL * sqrt(nDotV * nDotV * (1.0 - alphaSquared) + alphaSquared);
    const float smithL = nDotV * sqrt(nDotL * nDotL * (1.0 - alphaSquared) + alphaSquared);
    const float visibility = 0.5 / max(smithV + smithL, 1e-5);
    const vec3 f0 = mix(vec3(0.08 * material.y), clamp(albedo, 0.0, 1.0), material.z);
    const float x = 1.0 - vDotH;
    const float x2 = x * x;
    const vec3 fresnel = f0 + (1.0 - f0) * x2 * x2 * x;
    const vec3 diffuse = (1.0 - material.z) * (1.0 - fresnel) * albedo;
    const vec3 specular = min(pi * distribution * visibility * fresnel, vec3(12.0));
    return (diffuse + specular) * nDotL * attenuation * light.w * lightColor;
}

float rim_silhouette(vec2 point, float coverage, uint maps) {
    // Put the glancing light inside the matte, pointing toward its source.
    // A clip border is not a silhouette, and the light cannot create alpha.
    const float width = max(1.0, mix(0.0015, 0.008, p.rimColor.w) / max(p.p3.y, 1e-9));
    const vec2 samplePoint = point + p.rimLight.xy * width;
    const vec2 sourceUv = samplePoint * p.p3.xy;
    if (!inside_source(sourceUv)) return 0.0;
    if ((maps & kVfxAlpha) != 0u)
        return max(0.0, coverage - vfx_scalar(texture(u_alpha, sourceUv)));
    const vec2 tileUv = (samplePoint - p.p2.xy) / max(p.p2.zw, vec2(1.0));
    if (!inside_source(tileUv)) return 0.0;
    return max(0.0, coverage - texture(u_tex0, tileUv * p.uvMap.xy + p.uvMap.zw).a);
}

vec4 relight(vec4 source, vec3 albedo, vec3 material, vec3 normal, vec2 point,
             float nearness, float coverage, uint authoredMaps) {
    vec3 direction = p.p0.xyz;
    float attenuation = 1.0;
    if (p.lightGeometry.y > 0.5) {
        const float aspect = p.p3.y / max(p.p3.x, 1e-9);
        const vec2 position = (point * p.p3.xy - 0.5) * vec2(aspect, 1.0);
        // Relative near and far positions in a scene whose height is one.
        const vec3 surfacePosition = vec3(position, (nearness - 0.5) * 0.35);
        const vec3 toLight = p.p0.xyz * p.lightGeometry.z - surfacePosition;
        const float distanceSquared = max(dot(toLight, toLight), 0.0001);
        direction = toLight * inversesqrt(distanceSquared);
        const float lightRadius = mix(0.10, 0.52, p.depthOffset.w);
        attenuation = 1.0 / max(distanceSquared + lightRadius * lightRadius, 0.08);
    }
    const vec3 indirect = albedo * (1.0 - 0.85 * material.z) * (1.25 * p.p1.y * p.fillColor.rgb);
    const float minRoughness = authoredMaps != 0u ? 0.08 : mix(0.08, 0.32, p.depthOffset.w);
    vec3 direct = vec3(0.0);
    if (p.p0.w > 0.0) {
        const float visibility = depth_visibility(direction, point, nearness, authoredMaps, p.depthOffset.w);
        direct = direct_light(albedo, material, normal, vec4(direction, p.p0.w), p.color.rgb,
                              attenuation * visibility, minRoughness);
    }
    if (p.sideLight.w > 0.0) {
        const float visibility = depth_visibility(p.sideLight.xyz, point, nearness, authoredMaps, p.sideColor.w);
        direct += direct_light(albedo, material, normal, p.sideLight, p.sideColor.rgb,
                               visibility, mix(0.08, 0.32, p.sideColor.w));
    }
    if (p.rimLight.w > 0.0) {
        const float visibility = depth_visibility(p.rimLight.xyz, point, nearness, authoredMaps, p.rimColor.w);
        const float grazing = smoothstep(0.08, 0.38, 1.0 - normal.z)
                            * smoothstep(-0.12, 0.5, dot(normal, p.rimLight.xyz));
        const float edge = max(grazing * 0.35, rim_silhouette(point, coverage, authoredMaps));
        direct += albedo * p.rimColor.rgb * (p.rimLight.w * visibility * edge);
    }
    vec3 lit = (indirect + direct) * p.p1.z;
    lit = mix(vec3(aurea_luma(lit)), lit, p.fillColor.w);
    lit = max(mix(vec3(0.18), lit, p.p1.w), vec3(0.0));
    // In the authored workflow, even the highlight headroom is independent
    // of the baked lighting in the original clip.
    const vec3 original = authoredMaps != 0u ? albedo : source.rgb / max(source.a, 1e-6);
    lit = roll_off_highlights(lit, original);
    const float alpha = authoredMaps != 0u ? mix(source.a, coverage, p.p1.x) : source.a;
    return vec4(mix(source.rgb, lit * coverage, p.p1.x), alpha);
}

vec4 relight_vfx_maps(vec4 source, vec2 point) {
    const uint maps = uint(p.vfxMaps.x);
    const uint required = kVfxBase | kVfxNormal;
    const vec2 uv = point * p.p3.xy;
    if ((maps & required) != required || !inside_source(uv)) return source;

    const vec4 base = texture(u_baseColor, uv);
    const float coverage = (maps & kVfxAlpha) != 0u ? vfx_scalar(texture(u_alpha, uv)) : min(base.a, source.a);
    if (coverage <= 0.0) return source * (1.0 - p.p1.x);

    const vec3 albedo = unpremultiply(base).rgb;
    const vec4 encodedNormal = texture(u_normal, uv);
    const vec3 decodedNormal = (2.0 * aurea_linear_to_srgb(unpremultiply(encodedNormal).rgb) - 1.0)
                             * vec3(1.0, -1.0, 1.0);
    const float lengthSquared = dot(decodedNormal, decodedNormal);
    const vec3 normal = encodedNormal.a > 0.0 && lengthSquared > 1e-4
                      ? decodedNormal * inversesqrt(lengthSquared) : vec3(0.0, 0.0, 1.0);
    const vec3 material = vec3(
        (maps & kVfxRoughness) != 0u ? vfx_scalar(texture(u_roughness, uv)) : p.material.x,
        (maps & kVfxSpecular) != 0u ? vfx_scalar(texture(u_specular, uv)) : p.material.y,
        (maps & kVfxMetallic) != 0u ? vfx_scalar(texture(u_metallic, uv)) : p.material.z);
    const float nearness = (maps & kVfxDepth) != 0u ? vfx_nearness(uv) : 0.5;
    return relight(source, albedo, material, normal, point, nearness, coverage, maps);
}

void main() {
    const vec4 source = texture(u_tex0, v_uv * p.uvMap.xy + p.uvMap.zw);
    const int mode = int(p.lightGeometry.x);
    const vec2 point = p.p2.xy + v_uv * p.p2.zw;
    if (mode == 10) {
        o_color = estimate_intrinsics(source, point);
        return;
    }
    if (mode == 9) {
        o_color = relight_vfx_maps(source, point);
        return;
    }
    if (mode == 2) {
        o_color = data_pass(vec3(source.a), 1.0);
        return;
    }
    if (source.a <= 0.0) { o_color = source; return; }

    if (mode == 0) { o_color = legacy_lighting(source, point); return; }
    const vec3 original = source.rgb / max(source.a, 1e-6);
    const bool intrinsic = p.vfxMaps.z > 0.5;
    const vec4 estimate = intrinsic ? texture(u_materialEstimate, v_uv)
        : vec4(1.0, estimated_material(original), p.material.z);
    const vec3 material = estimate.gba;
    if (mode >= 6 && mode <= 8) {
        o_color = data_pass(vec3(material[mode - 6]), source.a);
        return;
    }

    const bool hasDepth = p.depthOffset.z > 0.5;
    if (!hasDepth && (mode == 3 || mode == 4)) {
        // The worker has not delivered this map yet.
        o_color = vec4(0.0);
        return;
    }
    const vec2 uv = depth_uv(point);
    const float center = hasDepth ? relative_depth(texture(u_tex1, uv).r) : 0.5;
    const float nearness = clamp(center, 0.0, 1.0);
    if (mode == 3) { o_color = data_pass(vec3(nearness), source.a); return; }

    const vec2 slope = hasDepth ? surface_slope(uv, center) : vec2(0.0);
    const vec3 normal = normalize(vec3(slope, 1.0));
    if (mode == 4) {
        // Encode XYZ with up +Y for downstream tangent-space use.
        o_color = data_pass(vec3(normal.x, -normal.y, normal.z) * 0.5 + 0.5, source.a);
        return;
    }
    // Preserve fine detail and dark ink at the original resolution. A dark
    // outline remains dark even if the analysis field straddles the line.
    const float ink = smoothstep(0.014, 0.085, aurea_luma(original));
    const float gain = 1.0 + (estimate.r - 1.0) * p.material.w * ink;
    const float glare = max(0.0, estimate.b - p.material.y) * smoothstep(0.22, 0.70, aurea_luma(original));
    const vec3 albedo = intrinsic ? max(original * gain - vec3(p.material.w * glare * 0.18), vec3(0))
        : estimated_base_color(original, normal);
    o_color = mode == 5 ? vec4(albedo * source.a, source.a)
                        : relight(source, albedo, material, normal, point, nearness, source.a, 0u);
}
