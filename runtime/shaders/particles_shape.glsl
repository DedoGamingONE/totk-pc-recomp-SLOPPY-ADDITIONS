// A particle's coverage at this pixel, for the picture (particles_fs.frag) and the motion vectors (particles_mv.frag)
layout(binding = 1) uniform sampler2D u_depth;      // the game's linear depth, full size (nearest)
layout(binding = 4) uniform sampler2D u_interior;   // its interior mask: green 1 in a house
layout(location = 0) in vec2 i_uv;
layout(location = 1) in vec4 i_light;
layout(location = 2) flat in vec4 i_a;
layout(location = 3) in vec2 i_mv;
layout(location = 4) flat in vec2 i_in;

float seg(vec2 p, vec2 a, vec2 b) {
    vec2 d = b - a;
    return length(p - a - d * clamp(dot(p - a, d) / dot(d, d), 0.0, 1.0));
}

// The outline (0..1) and, in shade, the drawing inside it
float shape(out float shade) {
    int kind = int(i_a.x);
    shade = 1.0;
    if (kind == KIND_BUTTERFLY) {
        // a forewing and a smaller, rounder hindwing, each widening from the body to its tip, with a dark hem and body
        vec2 p = i_uv, f = mat2(0.80, -0.60, 0.60, 0.80) * p, h = mat2(0.74, 0.67, -0.67, 0.74) * p;   // x along the wing
        float fx = f.x / 1.12, hx = h.x / 0.80;
        float fw = 0.42 * pow(clamp(fx, 0.0, 1.0), 0.75) * sqrt(clamp(1.0 - pow(max(fx, 0.0), 5.0), 0.0, 1.0));
        float hw = 0.36 * pow(clamp(hx, 0.0, 1.0), 0.6) * sqrt(clamp(1.0 - pow(max(hx, 0.0), 4.0), 0.0, 1.0));
        float d = min(max(abs(f.y) - fw, fx - 1.0), max(abs(h.y) - hw, hx - 1.0)), w = fwidth(d) + 0.02;
        float body = 1.0 - smoothstep(0.03, 0.07, seg(p, vec2(0.0, -0.28), vec2(0.0, 0.30)));
        float hem = smoothstep(-0.10, -0.02, d) * smoothstep(0.35, 0.75, max(fx, hx)), vein = 0.25 * (1.0 - smoothstep(0.0, 0.03, abs(f.y)));
        shade = mix(1.0 - vein, 0.10, max(hem, body)) * (0.75 + 0.35 * smoothstep(0.0, 0.6, length(p)));
        return max(1.0 - smoothstep(0.0, w, d), body);
    }
    if (kind == KIND_LEAF) {
        // two arcs meeting in a tip, with a rib
        vec2 p = i_uv;
        float half_w = 0.95 * (1.0 - p.y * p.y) * (0.72 - 0.25 * p.y), d = abs(p.x) - half_w, w = fwidth(d) + 0.02;
        shade = 1.0 - 0.35 * smoothstep(0.12, 0.03, abs(p.x)) - 0.15 * smoothstep(0.5, 1.0, abs(p.x) / max(half_w, 0.05));
        return smoothstep(w, -w, d) * step(abs(p.y), 0.99);
    }
    float r = length(i_uv);
    if (kind == KIND_FIREFLY || kind == KIND_SPARKLE || i_a.x == float(KIND_ASH) + 0.5) {
        // a bright core in a faint glow
        float core = exp(-r * r * 40.0), glow = exp(-r * r * 5.0) * smoothstep(1.0, 0.5, r);
        return core + 0.045 * glow;
    }
    if (kind == KIND_ASH) {   // a ragged flake, no two alike
        float an = atan(i_uv.y, i_uv.x), k = i_a.z * 40.0;
        float rim = 1.0 + 0.22 * sin(an * 2.0 + k) + 0.18 * sin(an * 5.0 + k * 1.7) + 0.12 * sin(an * 9.0 - k * 2.3);
        return 0.85 * (1.0 - smoothstep(0.55, 1.0, r * rim * 1.1));
    }
    if (kind == KIND_DRIP) {
        shade = 0.75 + 0.9 * smoothstep(0.5, 0.0, length(i_uv - vec2(-0.3, -0.35)));
        return smoothstep(1.0, 0.55, r);
    }
    return smoothstep(1.0, 0.25, r);
}

// How much of the particle this pixel shows: 0 behind the scene, softly fading as it touches a surface, and 0 where it
// would hang in a house (particles_vs.vert's inputs)
float seen() {
    float z = lin_z(texelFetch(u_depth, ivec2(gl_FragCoord.xy), 0).x);
    float v = smoothstep(0.0, i_a.w, z - i_a.y);
    if (pc.par.z > 0.5 && u.time.z > 0.5 && v > 0.0) {
        float g = textureLod(u_interior, gl_FragCoord.xy * u.size.zw, 0.0).g;
        // Over an interior's surfaces only a particle in the sun can be outside, in front of a doorway. With the
        // camera in the house (much of the picture an interior) only those well past the window are.
        v *= 1.0 - clamp(g, 0.0, 1.0) * (i_in.y > 0.5 ? smoothstep(0.1, 0.3, i_in.x) : 1.0);
        v *= mix(1.0, smoothstep(5.0, 9.0, i_a.y), smoothstep(0.15, 0.4, i_in.x));
    }
    return v;
}
