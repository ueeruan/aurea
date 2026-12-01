vec4 aurea_main(vec2 uv) {
    vec4 sourceColor = texture(aurea_source, uv);
#if AUREA_COMPUTE_VALID
    // Each pixel reads the single spark assigned to its cell.
    vec2 grid = vec2(8.0, 4.0);
    vec2 point = clamp(uv * grid, vec2(0.0), grid - 0.0001);
    uvec2 cell = uvec2(floor(point));
    uint index = cell.x + 8u * cell.y;
    vec4 spark = aurea_load_sparks(index);
    vec2 offset = fract(point) - spark.xy;
    float radius = length(offset);
    float core = 1.0 - smoothstep(0.022, 0.048, radius);
    float halo = 1.0 - smoothstep(0.04, 0.13, radius);
    float alpha = clamp(core + halo * 0.38, 0.0, 1.0);
    vec3 glowColor = mix(vec3(1.0, 0.19, 0.035), vec3(1.0, 0.86, 0.45), core);
    return vec4(glowColor * alpha, alpha) + sourceColor * (1.0 - alpha);
#else
    return sourceColor;
#endif
}
