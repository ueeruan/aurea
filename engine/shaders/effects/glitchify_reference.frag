#version 450
// =============================================================================
//  Aurea / shaders / effects / glitchify_reference.frag
//
//  Glitchify reference, compose pass (order of the native render 0x18005E570):
//    O = T (the transform/transition world of the first pass)
//    Channel Glitch:  O = mode(O, scale(split(T)), 100 %)
//    Color Glitch:    O = mode(O, corrupt(T), Opacity)      (bytes from the compute pass)
//    Image Glitch:    T' = pixel streak(T)
//                     O = mode(O, slice(T'), Slice Opacity)
//                     O = mode(O, blocks(T'), 100 %)
//    Compression:     O = compress(O)
//    Composite Over:  O over the original layer
//  Exact (REA): channel split offsets, block copy rule, mode selection. Own
//  approximations (documented in GlitchifyReference.cpp): channel-scale
//  ordering/fill, pixel-streak segments, the WebP slice damage, JPEG/dither.
// =============================================================================
#include "glitchify_reference_common.glsl"
#include "glitchify_reference_xfer.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_base;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_bytes;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_original;

ivec2 tex_size() { return textureSize(u_base, 0); }
vec2 to_px(vec2 texel) { return u.region.xy + (texel + 0.5) / vec2(tex_size()) * u.region.zw; }
ivec2 to_texel(vec2 px) { return ivec2(floor((px - u.region.xy) / u.region.zw * vec2(tex_size()))); }
vec4 base_at(ivec2 t, bool clampEdges, out bool inside) {
    const ivec2 s = tex_size();
    inside = all(greaterThanEqual(t, ivec2(0))) && all(lessThan(t, s));
    if (!inside && !clampEdges) return vec4(0.0);
    return texelFetch(u_base, clamp(t, ivec2(0), s - 1), 0);
}
vec4 base_at(ivec2 t) { bool unused; return base_at(t, true, unused); }

// Channel Glitch lives in glitchify_reference_channel.comp (scatter per line).
vec3 rgb2ycc(vec3 c) {
    const float y = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    return vec3(y, 128.0 + (c.b - y) * 0.564, 128.0 + (c.r - y) * 0.713);
}
vec3 ycc2rgb(vec3 y) {
    return vec3(y.x + 1.403 * (y.z - 128.0), y.x - 0.344 * (y.y - 128.0) - 0.714 * (y.z - 128.0), y.x + 1.773 * (y.y - 128.0));
}

// --- Image Glitch --------------------------------------------------------------
float luma_byte(vec4 b) { return (299.0 * b.r + 587.0 * b.g + 114.0 * b.b) / 1000.0; }
/// Glitch Slice: only the band rows carry the re-encoded copy; the rest of
/// the slice layer is transparent, so the transfer leaves it untouched.
vec4 slice_at(ivec2 t, vec2 px) {
    if (px.y < u.slice.x || px.y >= u.slice.x + u.slice.y || u.slice.y <= 0.0) return vec4(0.0);
    // Own stand-in for the native lossy WebP re-encode of the band with one
    // flipped bit (Quality → damage = u.slice.w). Observed on AE frames: from
    // a macroblock column on, the decoded band comes back blocky, lighter and
    // washed of colour, so Divide lightens the band while saturated parts
    // (whose decoded copy is near white) stay close to the original. Before
    // the noise-picked column it is clean.
    const vec4 c = base_at(t);
    const float breakX = u.compress.w;   // the same column for the whole frame: picked on the CPU
    if (px.x - u.region.x < breakX || u.slice.w <= 0.0) return c;
    const vec4 b = gx_to_bytes(c);
    const ivec2 origin = (t / 4) * 4;
    float mean = 0.0;
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) mean += luma_byte(gx_to_bytes(base_at(origin + ivec2(x, y))));
    const float luma = mix(luma_byte(b), mean / 16.0, 0.5);
    vec3 ycc = rgb2ycc(b.rgb);
    // Fitted on the AE 26.5 frames (Quality 10): luma lifted ~20 % toward
    // white, chroma kept at ~30 %, a small blue offset.
    ycc.yz = 128.0 + (ycc.yz - 128.0) * (1.0 - 0.78 * u.slice.w) + vec2(11.0, 0.0) * u.slice.w;
    ycc.x = luma + (255.0 - luma) * 0.22 * u.slice.w;
    return gx_from_bytes(vec4(clamp(ycc2rgb(ycc), 0.0, 255.0), b.a));
}
float cell_noise(ivec2 corner) {
    return gx_noise_map(trunc(float(corner.x) * u.block2.x), trunc(float(corner.y) * u.block2.x), u.block2.y, 100.0);
}
/// Glitch Block (native 0x180065A50/0x180065CD0): the layer is cut into
/// cells of Size px (row-major index i); a cell whose noise
/// v = map(x·G, y·G, 0..100) (x, y = the cell's corner px, G = Grouping)
/// reaches the threshold receives the cell (i − 3 + ⌊v/5⌋ mod 6) mod columns
/// horizontally and the row (r − 3 + ⌊v/5 + 4⌋ mod 6) vertically (no wrap).
/// Every other pixel of the block layer stays transparent.
vec4 block_at(ivec2 t, vec2 px) {
    if (u.block.y < 1.0 || u.block.z < 1.0) return vec4(0.0);
    const vec2 local = floor(px - u.region.xy + 1e-3);
    const ivec2 size = ivec2(u.block.yz);
    const int columns = max(1, int(ceil(max(u.layer.x, u.region.z) / u.block.y)));
    const ivec2 cell = ivec2(local) / size;
    const ivec2 corner = cell * size;
    // One noise per CELL: read from the cell texture when the frame has one.
    const float v = u.compress.w > 0.5 ? texelFetch(u_bytes, cell, 0).x : cell_noise(corner);
    if (v < u.block.x) return vec4(0.0);
    ivec2 from = corner;
    const int dir = int(u.block.w + 0.5);
    if (dir != 1) {
        const int index = cell.y * columns + cell.x - 3 + int(v / 5.0) % 6;
        if (index < 0) return vec4(0.0);
        from.x = (index % columns) * size.x;
    }
    if (dir != 0) from.y = (cell.y - 3 + int(v / 5.0 + 4.0) % 6) * size.y;
    // The copied size is clipped by the layer at both the source and the cell.
    const ivec2 layerSize = ivec2(max(u.layer.xy, u.region.zw));
    const ivec2 extent = min(min(size, layerSize - from), layerSize - corner);
    const ivec2 offset = ivec2(local) - corner;
    if (from.y < 0 || any(greaterThanEqual(offset, extent))) return vec4(0.0);
    return base_at(to_texel(px + vec2(from - corner)));
}

// --- Compression ---------------------------------------------------------------
vec4 compress(vec4 c, ivec2 t) {
    vec4 b = gx_to_bytes(c);
    if (u.compress.x > 0.0) {
        // Own stand-in for the JPEG pass: 8×8 block mean pulled in by strength.
        const ivec2 o = (t / 8) * 8;
        vec4 m = vec4(0.0);
        for (int y = 0; y < 8; y += 2) for (int x = 0; x < 8; x += 2) m += gx_to_bytes(base_at(o + ivec2(x, y)));
        m /= 16.0;
        b.rgb = mix(b.rgb, m.rgb, clamp(u.compress.x, 0.0, 1.0));
        const float q = 1.0 + 31.0 * clamp(u.compress.x, 0.0, 1.0);
        b.rgb = floor(b.rgb / q + 0.5) * q;
    }
    if (u.compress.y > 0.0) {
        // Own stand-in for the Floyd–Steinberg palette: ordered 4×4 threshold.
        const int idx = (t.x & 3) + (t.y & 3) * 4;
        const float bayer[16] = float[16](0., 8., 2., 10., 12., 4., 14., 6., 3., 11., 1., 9., 15., 7., 13., 5.);
        const float levels = mix(255.0, 2.0, clamp(u.compress.y, 0.0, 1.0));
        const float step_ = 255.0 / max(levels - 1.0, 1.0);
        b.rgb = clamp(floor(b.rgb / step_ + bayer[idx] / 16.0) * step_, 0.0, 255.0);
    }
    return gx_from_bytes(vec4(b.rgb, b.a));
}

void main() {
    // The native modules all work on ONE running world (local_ae8), each
    // composited back into it before the next reads it; stage = u.compress.z.
    const ivec2 t = ivec2(gl_FragCoord.xy);
    const vec2 px = to_px(vec2(t));
    vec4 O = base_at(t);
    const int stage = int(u.compress.z + 0.5);
    if (stage == 1) {
        // The noise of every Glitch Block cell, one texel per cell (r32f).
        O = vec4(cell_noise(t * ivec2(u.block.yz)));
    } else if (stage == 2) {
        // One rgba8 texel per pixel (pixel walk) or four r32f ones, A R G B (byte walk).
        const int x4 = t.x * 4;
        const vec4 b = u.compress.w > 0.5 ? floor(texelFetch(u_bytes, t, 0) * 255.0 + 0.5) : vec4(texelFetch(u_bytes, ivec2(x4 + 1, t.y), 0).x, texelFetch(u_bytes, ivec2(x4 + 2, t.y), 0).x,
                            texelFetch(u_bytes, ivec2(x4 + 3, t.y), 0).x, texelFetch(u_bytes, ivec2(x4, t.y), 0).x);
        O = gx_transfer(int(u.modes.y + 0.5), O, gx_from_bytes(b), u.block2.z);
    } else if (stage == 3) {
        O = gx_from_bytes(floor(texelFetch(u_bytes, t, 0) * 255.0 + 0.5));   // Pixel Streak, straight bytes
    } else if (stage == 4) {
        O = gx_transfer(int(u.modes.z + 0.5), O, slice_at(t, px), u.slice.z);
    } else {
        if (u.enables.z > 0.5) O = gx_transfer(int(u.modes.w + 0.5), O, block_at(t, px), 1.0);
        if (u.enables.w > 0.5) O = compress(O, t);
        if (u.transition.y > 0.5) {
            const vec4 original = texelFetch(u_original, t, 0);
            O = O + original * (1.0 - clamp(O.a, 0.0, 1.0));
        }
    }
    o_color = O;
}
