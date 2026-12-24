#version 450
// Rain on the lens (runtime/vk_rain_lens.c): beads of water on the glass, each showing the picture behind it small and
// upside down, as a drop does. Three sheets of them: fine spray, beads that sit and dry, and heavy drops that run down
// in fits and starts and leave small ones behind. Which cell of a sheet holds a drop, where and for how long comes from
// its number and the clock, so the drops move the same at every frame rate and stand still in a pause. Pixels without
// water are left alone.
layout(binding = 0) uniform sampler2D u_pic;                                  // a copy of the finished picture
layout(binding = 1, std430) readonly buffer Drips { uint head; float inside; uint pad[2]; } drips;   // particles_vs.vert
layout(push_constant) uniform PC {
    vec4 size;   // width, height, 1 / width, 1 / height
    vec4 par;    // x: the clock (s, wraps at 1024), y: how wet 0..1, z: 1 = dry in a house, w: unused
} pc;
layout(location = 0) out vec4 o_col;

const float WRAP = 1024.0;
uvec3 pcg3(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}
vec3 rnd(ivec2 c, uint k) { return vec3(pcg3(uvec3(uvec2(c + 4096), k)) >> 8u) / 16777216.0; }

float down(float a, float b, float x) { return 1.0 - smoothstep(a, b, x); }   // 1 below a .. 0 above b

vec3 best;   // xy: from the drop's middle, in its radius; z: the radius (picture heights), 0: no drop here

void drop(vec2 p, vec2 at, vec2 squash, float r) {
    if (r < 0.0008) return;
    vec2 d = (p - at) / (r * squash);
    if (dot(d, d) < 1.0 && r > best.z) best = vec3(d, r);
}

// Drops that sit: one a cell of side s at most, living its turn of about life seconds
void sheet(vec2 p, float s, float r0, float r1, float life, float t, float wet, uint seed) {
    ivec2 c = ivec2(floor(p / s));
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            ivec2 k = c + ivec2(x, y);
            vec3 h = rnd(k, seed);
            float turns = round(WRAP / (life * (0.7 + 0.6 * h.x))), a = t / WRAP * turns + h.y;
            uint cycle = uint(floor(mod(a, turns)));
            float age = fract(a);
            vec3 g = rnd(k, seed + 1u + cycle * 7u), g2 = rnd(k, seed + 2u + cycle * 7u);
            if (g.z >= wet) continue;
            float r = mix(r0, r1, g2.x * g2.x) * smoothstep(0.0, 0.015, age) * down(0.45, 1.0, age);
            vec2 at = (vec2(k) + 0.15 + 0.7 * g.xy) * s;
            // not quite round
            float an = g2.y * 6.2832;
            vec2 q = p - at;
            r *= 1.0 + 0.13 * sin(atan(q.y, q.x) * 2.0 + an) + 0.07 * sin(atan(q.y, q.x) * 3.0 + an * 2.0);
            drop(p, at, vec2(0.95, 1.08), r);
        }
}

// The way a heavy drop has run at x of its turn, 0..1: rests and slides
float run(float x, float h) { return clamp(x + 0.055 * sin(x * 31.0 + h * 6.28) + 0.03 * sin(x * 57.0 + h * 17.0), 0.0, 1.2); }

void runners(vec2 p, float w, float t, float wet, uint seed) {
    int c = int(floor(p.x / w));
    for (int x = -1; x <= 1; x++) {
        ivec2 k = ivec2(c + x, 0);
        vec3 h = rnd(k, seed);
        float turns = round(WRAP / (7.0 + 9.0 * h.x)), a = t / WRAP * turns + h.y;
        uint cycle = uint(floor(mod(a, turns)));
        float age = fract(a);
        vec3 g = rnd(k, seed + 1u + cycle * 5u);
        if (g.z >= wet) continue;
        float y0 = -0.1 + 0.5 * g.x, r = 0.010 + 0.009 * g.y, x0 = (float(k.x) + 0.25 + 0.5 * g.x) * w;
        float slide = clamp(age * 1.6 - 0.15, 0.0, 1.0), y = y0 + 1.3 * run(slide, g.y) * step(0.001, slide);
        float bend = 0.006 * sin(y * 21.0 + g.y * 9.0) + 0.003 * sin(y * 47.0);
        drop(p, vec2(x0 + bend, y), vec2(0.86, 1.25), r * smoothstep(0.0, 0.05, age));
        // the small ones left on its way, drying from the top
        float step_ = 0.021, n = floor(p.y / step_);
        for (int j = -1; j <= 1; j++) {
            float yy = (n + float(j) + 0.5) * step_;
            vec3 b = rnd(ivec2(k.x, int(n) + j), seed + 3u + cycle * 5u);
            yy += (b.x - 0.5) * step_ * 0.7;
            float past = y - yy;
            if (yy < y0 || past < r) continue;
            float bx = 0.006 * sin(yy * 21.0 + g.y * 9.0) + 0.003 * sin(yy * 47.0) + (b.y - 0.5) * r * 0.8;
            drop(p, vec2(x0 + bx, yy), vec2(1.0, 1.1), r * (0.18 + 0.3 * b.z) * down(0.05, 0.75, past) * down(0.9, 1.0, age));
        }
    }
}

void main() {
    float wet = pc.par.y * (pc.par.z > 0.5 ? 1.0 - smoothstep(0.1, 0.6, drips.inside) : 1.0);
    if (wet < 0.004) discard;
    vec2 px = gl_FragCoord.xy, p = px * pc.size.w;   // in picture heights
    float t = pc.par.x;
    best = vec3(0.0);
    sheet(p, 0.034, 0.0016, 0.0042, 5.0, t, wet * 0.55, 11u);
    sheet(p, 0.095, 0.0050, 0.0170, 9.0, t, wet * 0.38, 23u);
    runners(p, 0.10, t, wet * 0.62, 41u);
    if (best.z <= 0.0) discard;
    float r2 = dot(best.xy, best.xy), z = sqrt(max(1.0 - r2, 0.0));
    // A drop bends the light more toward its rim: the middle shows nearly the picture behind it, the rim the far side
    vec2 off = -best.xy * best.z * (1.5 + 9.0 * r2);
    vec2 uv = clamp((px + off * pc.size.y) * pc.size.zw, vec2(0.002), vec2(0.998));
    float blur = best.z * pc.size.y * 0.10;
    vec3 c = texture(u_pic, uv).rgb * 0.4;
    for (int i = 0; i < 4; i++) {
        vec2 o = vec2(i == 0 ? 1.0 : i == 1 ? -1.0 : 0.0, i == 2 ? 1.0 : i == 3 ? -1.0 : 0.0) * blur;
        c += texture(u_pic, uv + o * pc.size.zw).rgb * 0.15;
    }
    c *= mix(0.72, 1.06, z) + 0.12 * best.y;                                   // darker above, lighter below, as the sky falls in upside down
    c += (c + 0.02) * 0.9 * down(0.0, 0.30, length(best.xy - vec2(-0.35, -0.42)));   // a glint of the light above
    float edge = down(max(1.0 - 2.5 / (best.z * pc.size.y), 0.3), 1.0, sqrt(r2));
    o_col = vec4(c, edge * min(wet * 6.0, 1.0));
}
