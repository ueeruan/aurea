#version 450
#include "../common/bindings.glsl"
#include "../common/color.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_source;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 motion[13]; // normalized shift xy, rotation, inverse zoom
    vec4 geometry;  // aspect, half texel xy, shutter taps
    vec4 glitch;    // style, distortion, chromatic offset, divisions
    vec4 controls;  // perspective, preset seed, frame from cut, envelope
} p;

float noiseCell(vec2 cell) {
    vec3 a = fract(vec3(cell.xyx) * 0.1031 + p.controls.y * 0.0174533);
    a += dot(a, a.yzx + 33.33);
    return fract((a.x + a.y) * a.z);
}

vec2 lookupUV(vec2 uv) {
    vec2 mirrored = 1.0 - abs(mod(uv, 2.0) - 1.0);
    return clamp(mirrored, p.geometry.yz, 1.0 - p.geometry.yz);
}

vec2 periodicTile(vec2 uv, vec4 tile, bool mirrored) {
    vec2 q = (uv - tile.xy) * tile.zw;
    vec2 cell = floor(q + 0.5);
    vec2 local = q - cell;
    if (mirrored) local *= 1.0 - 2.0 * mod(cell, 2.0);
    return local + 0.5;
}

vec3 tintedSource(vec2 uv) {
    vec4 pixel = texture(u_source, lookupUV(uv * p.motion[0].xy + p.motion[0].zw));
    vec3 encoded = linear_to_srgb(pixel.rgb / max(pixel.a, 1e-6));
    float gray = clamp(dot(encoded, vec3(.299, .587, .114)), 0.0, 1.0);
    return mix(encoded, mix(p.motion[1].rgb, p.motion[2].rgb, gray), p.motion[1].a);
}

vec2 cameraUV(vec2 uv, vec4 motion, int style) {
    vec2 axis = vec2(p.geometry.x, 1.0);
    vec2 center = (uv - 0.5) * axis;
    float c = cos(motion.z), s = sin(motion.z);
    center = mat2(c, s, -s, c) * center * motion.w;
    if (abs(p.controls.x) > 0.0001) {
        vec2 normal = normalize(vec2(motion.x, motion.y) + vec2(0.0001, 0.0));
        center /= max(0.45, 1.0 + dot(center / axis, normal) * abs(p.controls.x));
    }
    if (style == 2) center *= 1.0 + dot(center / axis, center / axis) * p.glitch.y;
    return center / axis + 0.5 + motion.xy;
}

vec2 signalUV(vec2 uv, int style, out float scan) {
    float amount = p.glitch.y;
    float cells = max(p.glitch.w, 1.0);
    float t = p.controls.z;
    float band = floor(uv.y * cells);
    vec2 cell = floor(uv * cells);
    scan = 0.0;
    if (style == 4) {
        float jump = noiseCell(vec2(band, t)) - 0.5;
        uv.x += jump * amount * 0.65;
    } else if (style == 5) {
        vec2 block = vec2(noiseCell(cell + vec2(0.0, t)), noiseCell(cell.yx + vec2(t, 19.0)));
        uv += (block - 0.5) * amount * step(0.48, block.x) * vec2(0.64, 0.28);
    } else if (style == 6) {
        float pulse = sin(uv.y * (52.0 + cells) + t * 1.31);
        uv.x += (pulse * 0.07 + (noiseCell(vec2(band, t)) - 0.5) * 0.14) * amount;
        scan = sin(uv.y * 400.0) * amount * 0.17;
    } else if (style == 7) {
        float pixelMask = step(0.35, noiseCell(cell + vec2(t * 0.5, 0.0)));
        vec2 pixel = (floor(uv * cells * 1.8) + 0.5) / (cells * 1.8);
        uv = mix(uv, pixel, clamp(amount * pixelMask * 1.8, 0.0, 1.0));
        uv.x += (noiseCell(vec2(band, floor(t * 0.5))) - 0.5) * amount * 0.12;
    } else if (style == 8) {
        float a = noiseCell(vec2(cell.x, t));
        float b = noiseCell(vec2(cell.y, t - 11.0));
        uv += (vec2(b, a) - 0.5) * amount * vec2(0.46, 0.3);
    } else if (style == 9) {
        vec2 phase = uv.yx * (5.0 + cells) + vec2(t * 0.91, -t * 1.17);
        uv += (sin(phase) + sin(phase * 2.71 + 1.5)) * amount * vec2(0.065, 0.025);
    } else if (style == 10) {
        float packet = noiseCell(vec2(floor(band * 0.4), floor(t * 0.66)));
        uv.x += step(0.68, packet) * (packet - 0.49) * amount;
        scan = (noiseCell(cell + t) - 0.5) * amount * 0.45;
    }
    return uv;
}

void main() {
    int style = int(p.glitch.x + 0.5);
    int taps = clamp(int(p.geometry.w + 0.5), 1, 13);
    if (style == 11) {
        // This exposure follows measured Transform controls instead of decoding
        // adjacent media or rendering the full composition multiple times.
        vec4 exposure = vec4(0.0);
        vec3 point = vec3(v_uv, 1.0);
        vec2 halfTexel = p.geometry.yz;
        vec2 extent = max(p.controls.xy, vec2(1.0));
        vec2 extra = (extent - 1.0) * 0.5;
        bvec2 tiled = greaterThan(extent, vec2(1.0));
        for (int i = 0; i < min(taps, 6); ++i) {
            vec4 x = p.motion[2*i], y = p.motion[2*i+1];
            vec2 uv = vec2(dot(x.xyz, point), dot(y.xyz, point));
            vec2 coverage = clamp((min(uv, 1.0 - uv) + extra) / (2.0*halfTexel) + 0.5, 0.0, 1.0);
            vec2 repeated = p.controls.z > 0.5 ? fract(uv) : lookupUV(uv);
            vec2 sampleUV = clamp(mix(uv, repeated, tiled), halfTexel, 1.0 - halfTexel);
            exposure += texture(u_source, sampleUV) * (x.w*coverage.x*coverage.y);
        }
        o_color = exposure / float(min(taps, 6));
        return;
    }
    if (style == 12) {
        vec4 color = vec4(0.0);
        vec3 point = vec3(v_uv, 1.0);
        int count = clamp(int(p.geometry.w + 0.5), 1, 25);
        for (int i = 0; i < count; ++i) {
            // Integrate the half-frame shutter between the five sampled poses.
            float phase = 4.0 * (float(i) + 0.5) / float(count);
            int left = int(phase) * 2;
            float fraction = fract(phase);
            vec4 x = mix(p.motion[left], p.motion[left+2], fraction);
            vec4 y = mix(p.motion[left+1], p.motion[left+3], fraction);
            vec2 uv = vec2(dot(x.xyz, point), dot(y.xyz, point));
            uv = periodicTile(uv, p.controls, p.glitch.z > 0.5);
            uv = periodicTile(uv, p.motion[12], p.glitch.y > 0.5);
            vec3 tiled = vec3(uv, 1.0);
            uv = vec2(dot(p.motion[10].xyz, tiled), dot(p.motion[11].xyz, tiled));
            vec4 sampleColor = texture(u_source, uv);
            // Match the measured SDR shutter response and carry the same
            // premultiplied coverage through the exposure.
            if (count > 1)
                sampleColor.rgb = linear_to_srgb(sampleColor.rgb / max(sampleColor.a, 1e-6)) * sampleColor.a;
            color += sampleColor * (x.w * p.motion[10].w);
        }
        color /= float(count);
        if (count > 1)
            color.rgb = srgb_to_linear(color.rgb / max(color.a, 1e-6)) * color.a;
        o_color = color;
        return;
    }
    if (style == 13) {
        // Tint both relief taps and apply the resulting edge color with the
        // measured Hard Light blend in the non-linear working space.
        vec4 base = texture(u_source, v_uv * p.motion[0].xy + p.motion[0].zw);
        vec3 encoded = linear_to_srgb(base.rgb / max(base.a, 1e-6));
        vec2 shifted = v_uv - p.controls.xy;
        vec3 gradient = tintedSource(shifted + p.controls.zw) - tintedSource(shifted - p.controls.zw);
        vec3 relief = clamp(0.5 + p.glitch.y * gradient, 0.0, 1.0);
        vec3 rgb = clamp(encoded, 0.0, 1.0);
        vec3 lit = mix(2.0 * rgb * relief, 1.0 - 2.0 * (1.0 - rgb) * (1.0 - relief), step(0.5, relief));
        o_color = vec4(srgb_to_linear(max(lit + encoded - rgb, vec3(0.0))) * base.a, base.a);
        return;
    }
    float scan;
    vec2 effectUV = signalUV(v_uv, style, scan);
    vec4 color = vec4(0.0);
    for (int i = 0; i < taps; ++i) {
        vec2 uv = cameraUV(effectUV, p.motion[i], style);
        vec4 base = texture(u_source, lookupUV(uv));
        if (p.glitch.z > 0.00001) {
            vec2 separation = vec2(p.glitch.z, style >= 4 ? p.glitch.z * 0.13 : 0.0);
            vec4 a = texture(u_source, lookupUV(uv + separation));
            vec4 b = texture(u_source, lookupUV(uv - separation));
            // Keep channels associated with the matte from the middle sample.
            base.r = a.a > 0.0001 ? a.r * base.a / a.a : base.r;
            base.b = b.a > 0.0001 ? b.b * base.a / b.a : base.b;
        }
        color += base;
    }
    color /= float(taps);
    if (style == 5) {
        vec2 tiles = vec2(p.glitch.w * 0.54, p.glitch.w * 0.42);
        float packet = noiseCell(floor(v_uv * tiles) + vec2(p.controls.z, -p.controls.z));
        vec3 tint = packet > 0.88 ? vec3(0.22, 1.08, 1.14) : vec3(1.13, 0.56, 0.77);
        color.rgb *= mix(vec3(1.0), tint, smoothstep(0.73, 0.96, packet) * p.controls.w * 0.63);
    }
    o_color = vec4(max(color.rgb * (1.0 + scan), vec3(0.0)), color.a);
}
