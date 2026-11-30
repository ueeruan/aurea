vec4 aurea_main(vec2 uv) {
    vec4 base = texture(aurea_source, uv);
    if (!AUREA_DEPTH_VALID) return base;
    float sceneDistance = aurea_depth(uv);
    if (sceneDistance >= AUREA_DEPTH_SKY) return base;
    float haze = smoothstep(100.0, 800.0, sceneDistance);
    return mix(base, vec4(vec3(0.18, 0.26, 0.36) * base.a, base.a), haze);
}
