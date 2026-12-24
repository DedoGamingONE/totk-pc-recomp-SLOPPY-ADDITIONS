#version 450
#extension GL_GOOGLE_include_directive : require
// World particles (runtime/vk_particles.c): the place, shape and light of each one, from its number and the clock
// alone. Nothing is stored from frame to frame: a particle's path is a function of time, so it moves the same at every
// frame rate, stands still when the clock does, and the place it had a frame ago, which the motion vectors need, is the
// same function a step earlier.
//
// The kinds around the camera fill a box that repeats through the world: a particle lies at a fixed place of that
// lattice plus its own drift, and the copy nearest to the camera is the one drawn. The box's faces fade out, so the
// change from one copy to the next never shows. All speeds and swings are whole numbers of turns in the clock's 1024 s,
// so nothing jumps when it wraps. A placed emitter's particles live in a small column at its place instead.
// Drips (rain_drips.comp finds their edges) are read from a buffer: where one hangs and since when.
#include "particles.glsl"
layout(binding = 2) uniform sampler2DArray u_shadow;   // the game's four shadow cascades (nearest)
layout(binding = 3) uniform samplerCube u_env;         // its environment cube, a coarse level
layout(binding = 4) uniform sampler2D u_interior;      // its interior mask: green 1 in a house
struct Drip { vec4 at; };                              // xyz: world place, w: the clock when it formed; w < 0: none
layout(binding = 5, std430) readonly buffer Drips { uint head; float inside; uint pad[2]; Drip d[]; } drips;

layout(location = 0) out vec2 o_uv;
layout(location = 1) out vec4 o_light;                 // rgb: light on it (its colour included), a: opacity
layout(location = 2) flat out vec4 o_a;                // the kind, view depth (m), a random number, softness (m)
layout(location = 3) out vec2 o_mv;                    // window position a frame ago minus now, pixels, no jitter
layout(location = 4) flat out vec2 o_in;               // x: how much of the picture is an interior, y: 1 in sunlight

const float TAU = 6.28318530718, WRAP = 1024.0;

uvec3 pcg3(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}
vec3 rnd(uint i, uint k) { return vec3(pcg3(uvec3(i, k, uint(pc.par.w))) >> 8u) / 16777216.0; }

// A swing of about f turns a second, a whole number of turns in the clock's length
float swing(float f, float phase, float t) { return sin(TAU * (round(f * WRAP) / WRAP * t + phase)); }
// How far, in whole boxes and parts of one, a speed of about v m/s has gone at t in a box of L metres
float drift(float v, float L, float t) { return round(v * WRAP / L) / WRAP * t; }
float drift_v(float v, float L) { return round(v * WRAP / L) / WRAP * L; }

vec3 to_view(vec3 w) { return vec3(dot(u.view[0].xyz, w), dot(u.view[1].xyz, w), dot(u.view[2].xyz, w)); }

// The kind's own wander round its place (m)
vec3 wander(int kind, vec3 a, vec3 b, float t) {
    if (kind == KIND_FIREFLY)
        return vec3(swing(0.05 + 0.05 * a.x, b.x, t) * 0.9 + swing(0.19 + 0.1 * a.y, b.y, t) * 0.25,
                    swing(0.07 + 0.06 * a.z, b.z, t) * 0.35 + swing(0.23, a.x, t) * 0.12,
                    swing(0.05 + 0.05 * b.x, a.y, t) * 0.9 + swing(0.17 + 0.1 * b.y, a.z, t) * 0.25);
    if (kind == KIND_BUTTERFLY)
        return vec3(swing(0.06 + 0.05 * a.x, b.x, t) * 1.9 + swing(0.31 + 0.2 * a.y, b.y, t) * 0.4,
                    swing(0.13 + 0.1 * a.z, b.z, t) * 0.3 + swing(0.9 + 0.4 * b.y, a.x, t) * 0.10,
                    swing(0.05 + 0.05 * b.x, a.y, t) * 1.9 + swing(0.27 + 0.2 * b.y, a.z, t) * 0.4);
    if (kind == KIND_LEAF)
        return vec3(swing(0.35 + 0.2 * a.x, b.x, t) * 0.45, swing(0.7 + 0.4 * a.x, b.x + 0.25, t) * 0.10,
                    swing(0.29 + 0.2 * a.y, b.y, t) * 0.45);
    if (kind == KIND_ASH || kind == KIND_SPARKLE)
        return vec3(swing(0.21 + 0.3 * a.x, b.x, t) * 0.30, swing(0.4 + 0.3 * a.z, b.z, t) * 0.08,
                    swing(0.23 + 0.3 * a.y, b.y, t) * 0.30);
    return vec3(swing(0.25 + 0.3 * a.x, b.x, t) * 0.16, 0.0, swing(0.22 + 0.3 * a.y, b.y, t) * 0.16);
}

// The speed a kind falls (below 0) or rises at, m/s
float climb(int kind, vec3 a, bool ember) {
    if (kind == KIND_LEAF) return -(0.55 + 0.5 * a.z);
    if (kind == KIND_SNOW) return -(0.75 + 0.7 * a.z);
    if (kind == KIND_ASH) return ember ? 0.5 + 0.9 * a.z : -(0.18 + 0.25 * a.z);
    if (kind == KIND_SPARKLE) return 0.12 + 0.2 * a.z;
    return 0.0;
}

// 1 when the light reaches the view-space point; d: how far on the light goes until it meets a surface (m), below 0
// behind one, 1e6 outside the maps
float lit(vec3 P, out float d) {
    d = 1e6;
    if (u.time.y <= 0.0) return 1.0;
    float z = -P.z;
    int c = int(z > u.splits.x) + int(z > u.splits.y) + int(z > u.splits.z);
    vec4 v = vec4(P, 1.0);
    float w = dot(u.m[c * 4 + 3], v);
    if (abs(w) < 1e-6) return 1.0;
    vec3 s = vec3(dot(u.m[c * 4], v), dot(u.m[c * 4 + 1], v), dot(u.m[c * 4 + 2], v)) / w;
    if (any(lessThan(s.xy, vec2(0.0))) || any(greaterThan(s.xy, vec2(1.0))) || s.z >= 1.0) return 1.0;
    float dep = textureLod(u_shadow, vec3(s.xy, float(c)), 0.0).r;
    d = (dep - s.z) * abs(w) / max(length(u.m[c * 4 + 2].xyz), 1e-9);
    return s.z - 0.002 <= dep ? 1.0 : 0.0;
}

vec3 sky_light() {   // the surroundings' light from all sides, more of it from above
    if (u.time.w < 0.5) return vec3(0.15);
    vec3 s = textureLod(u_env, vec3(0, 1, 0), 0.0).rgb * 2.0 + textureLod(u_env, vec3(1, 0.2, 0), 0.0).rgb +
             textureLod(u_env, vec3(-1, 0.2, 0), 0.0).rgb + textureLod(u_env, vec3(0, 0.2, 1), 0.0).rgb +
             textureLod(u_env, vec3(0, 0.2, -1), 0.0).rgb + textureLod(u_env, vec3(0, -1, 0), 0.0).rgb;
    return max(s / 7.0, vec3(0.0));
}

float inside_share() {
    if (u.time.z < 0.5) return 0.0;
    float s = 0.0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) s += textureLod(u_interior, (vec2(x, y) + 0.5) / 4.0, 0.0).g;
    return s / 16.0;
}

void gone() {
    gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
    o_uv = vec2(0.0), o_light = vec4(0.0), o_a = vec4(0.0), o_mv = vec2(0.0), o_in = vec2(0.0);
}

void main() {
    int kind = int(pc.off.w);
    uint id = uint(gl_InstanceIndex);
    int corner = gl_VertexIndex % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner >= 2 && corner != 3 ? 1.0 : -1.0);
    vec3 a = rnd(id, 1u), b = rnd(id, 2u), e = rnd(id, 3u);
    float t = u.time.x, dt = u.dcam.w, tp = t - dt, alpha = pc.wind.w, size = pc.par.x * (0.7 + 0.6 * e.x);
    bool ember = kind == KIND_ASH && e.y < (pc.box.x > 0.0 ? 0.35 : 0.85);   // a placed one is a fire: mostly embers
    if (ember) size *= 1.7;
    vec3 rel, prel, move;   // relative to the camera, world axes (m); the move since the frame before

    if (kind == KIND_DRIP) {
        vec4 at = drips.d[id].at;
        if (at.w < 0.0) { gone(); return; }
        float age = mod(t - at.w, WRAP), hang = 0.35 + 0.9 * a.x, fall = max(age - hang, 0.0);
        if (age > hang + 1.5) { gone(); return; }
        float pfall = max(age - dt - hang, 0.0);
        rel = at.xyz - u.cam.xyz;
        rel.y -= 4.905 * fall * fall;
        move = vec3(0.0, -4.905 * (fall * fall - pfall * pfall), 0.0);
        size *= smoothstep(0.0, hang, age);
        alpha *= smoothstep(hang + 1.5, hang + 1.2, age);
        e.z = 9.81 * fall;   // its speed, for the streak
    } else if (pc.box.x > 0.0) {   // around the camera
        vec3 L = pc.box.xyz;
        float cv = climb(kind, a, ember);
        vec3 f = fract(b + pc.off.xyz + vec3(0.0, drift(cv, L.y, t), 0.0)) - 0.5;
        rel = f * L;
        vec3 edge = abs(f) * 2.0;
        alpha *= smoothstep(1.0, 0.8, max(edge.x, max(edge.y, edge.z)));
        vec3 w1 = wander(kind, a, e, t);
        move = pc.wind.xyz + vec3(0.0, drift_v(cv, L.y) * dt, 0.0) + w1 - wander(kind, a, e, tp);
        rel += w1;
    } else {   // a placed emitter: its own column, each particle living its own turn again and again
        float R = pc.box.y, H = pc.box.z, r = sqrt(b.x) * R, an = TAU * b.y, cv = climb(kind, a, ember);
        vec3 w1 = wander(kind, a, e, t), w0 = wander(kind, a, e, tp);
        vec3 p1 = vec3(cos(an) * r, 0.0, sin(an) * r), p0 = p1;
        if (cv == 0.0) {
            p1.y = p0.y = 0.3 + b.z * min(H, 2.2);
        } else {
            float turns = round(abs(cv) * WRAP / H) / WRAP, x1 = fract(turns * t + b.z), x0 = x1 - turns * dt;
            p1.y = cv > 0.0 ? x1 * H : (1.0 - x1) * H, p0.y = cv > 0.0 ? x0 * H : (1.0 - x0) * H;
            alpha *= smoothstep(0.0, 0.08, x1) * smoothstep(1.0, cv > 0.0 ? 0.45 : 0.9, x1);
            if (cv > 0.0) p1.xz *= 0.35 + 0.65 * x1, p0.xz *= 0.35 + 0.65 * x0;
        }
        rel = pc.off.xyz + p1 + w1;
        move = p1 + w1 - p0 - w0;
    }
    vec3 P = to_view(rel);
    float z = -P.z;
    if (z < 0.12 || alpha <= 0.0) { gone(); return; }
    float len;
    float sunlit = lit(P, len);

    // Fireflies and butterflies keep near the ground: its height under them comes from the shadow maps, along the light
    // that reaches them, or, in the shade, from Link's feet
    if ((kind == KIND_FIREFLY || kind == KIND_BUTTERFLY) && pc.box.x > 0.0) {
        float top = kind == KIND_FIREFLY ? 3.2 : 2.6;
        float h = sunlit > 0.5 && len < 1e5 ? len * u.time.y : u.player.w > 0.5 ? rel.y - u.player.y : 1.0;
        alpha *= smoothstep(top, top * 0.6, h) * smoothstep(-6.0, -4.0, h);
    }
    // Nothing right in front of the lens
    if (kind == KIND_BUTTERFLY || kind == KIND_LEAF) alpha *= smoothstep(0.9, 1.3, z);   // whole or not there: no glassy wings
    else alpha *= smoothstep(0.35, kind == KIND_SNOW || kind == KIND_DRIP ? 1.2 : kind == KIND_ASH ? 3.0 : 1.8, z);
    if (alpha <= 0.002) { gone(); return; }

    // ---- shape: two axes (world, m) the quad spans, and its normal
    vec3 right = u.view[0].xyz, up = u.view[1].xyz, back = u.view[2].xyz, ax = right, ay = up, n = back;
    vec2 uv = q;
    if (kind == KIND_BUTTERFLY) {
        vec3 ah = wander(kind, a, e, t + 0.08) - wander(kind, a, e, t);
        vec3 fw = normalize(vec3(ah.x, 0.0, ah.z) + vec3(1e-4, 0.0, 0.0));
        vec3 side = vec3(-fw.z, 0.0, fw.x) * (gl_VertexIndex < 6 ? 1.0 : -1.0);
        // it beats its wings in bursts and glides between them
        float burst = smoothstep(-0.5, 0.2, swing(0.33 + 0.2 * a.y, b.x, t));
        float fold = mix(0.35, 0.75 + 0.75 * swing(7.0 + 3.0 * a.x, b.y, t), burst);
        vec3 out_ = normalize(side * cos(fold) + vec3(0.0, 1.0, 0.0) * sin(fold));
        fw = normalize(fw + vec3(0.0, 0.35, 0.0));
        ax = out_, ay = fw, n = normalize(cross(out_, fw));
        uv = vec2(q.x * 0.5 + 0.5, q.y);   // x: from the body to the wing's tip
        rel += ax * uv.x * size + ay * uv.y * size;
    } else if (kind == KIND_LEAF) {
        vec3 axis = normalize(e - 0.5 + vec3(0.0, 0.02, 0.0));
        float turn = TAU * (round((0.25 + 0.5 * a.y) * WRAP) / WRAP * t + b.x), cs = cos(turn), sn = sin(turn);
        vec3 r0 = normalize(cross(axis, vec3(0.31, 0.2, 0.93))), r1 = cross(axis, r0);
        ax = r0 * cs + r1 * sn;
        ay = normalize(mix(axis, cross(axis, ax), 0.35));
        ay = normalize(ay - ax * dot(ax, ay));
        n = cross(ax, ay);
        rel += ax * q.x * size * 0.55 + ay * q.y * size;
    }
    float px_m = z / (u.proj.y * 0.5 * u.size.y);   // metres a pixel covers at this depth
    if (kind == KIND_DRIP) {
        // a drop's streak over a fiftieth of a second, never thinner than a pixel
        float thick = max(size, 0.8 * px_m), streak = max(thick, 0.5 * e.z * 0.02);
        alpha *= min(size / thick, 1.0);
        vec3 toward = normalize(rel);
        ax = normalize(cross(vec3(0.0, 1.0, 0.0), toward));
        rel += ax * q.x * thick + vec3(0.0, 1.0, 0.0) * q.y * streak;
    } else if (kind != KIND_BUTTERFLY && kind != KIND_LEAF) {
        // round ones: never under a pixel or so, dimmed instead
        float s = max(size, 0.9 * px_m);
        alpha *= (size * size) / (s * s);
        rel += (right * q.x + up * q.y) * s;
    }

    // ---- its light
    vec3 amb = sky_light(), sun = u.sunc.rgb * sunlit / 3.14159;
    float nl = abs(dot(n, u.sun.xyz));
    vec3 c;
    if (kind == KIND_FIREFLY) {
        float blink = 0.5 + 0.5 * swing(0.16 + 0.12 * a.y, b.y, t);
        c = mix(vec3(0.62, 1.0, 0.18), vec3(1.0, 0.82, 0.25), e.z) * pc.par.y * (0.08 + pow(blink, 3.0));
    } else if (kind == KIND_BUTTERFLY) {
        vec3 k = e.z < 0.35 ? vec3(0.85, 0.85, 0.80) : e.z < 0.6 ? vec3(0.90, 0.72, 0.12)
               : e.z < 0.8 ? vec3(0.12, 0.32, 0.80) : vec3(0.85, 0.33, 0.06);
        c = k * (amb + sun * (0.25 + 0.65 * nl));
    } else if (kind == KIND_LEAF) {
        vec3 k = e.z < 0.45 ? mix(vec3(0.16, 0.28, 0.05), vec3(0.34, 0.38, 0.07), a.x)
               : e.z < 0.8 ? mix(vec3(0.55, 0.38, 0.06), vec3(0.52, 0.20, 0.04), a.x) : vec3(0.24, 0.13, 0.06);
        c = k * (amb + sun * (0.2 + 0.7 * nl));
    } else if (kind == KIND_ASH) {
        float flick = 0.65 + 0.35 * swing(2.0 + 3.0 * a.x, b.z, t);
        c = ember ? mix(vec3(1.0, 0.24, 0.03), vec3(1.0, 0.48, 0.10), a.z) * pc.par.y * flick
                  : vec3(0.22 + 0.2 * a.x) * (amb + sun * 0.5);
    } else if (kind == KIND_SPARKLE) {
        float tw = pow(0.5 + 0.5 * swing(0.7 + 0.8 * a.x, b.z, t), 6.0);
        c = mix(vec3(0.55, 0.85, 1.0), vec3(1.0, 0.92, 0.65), e.z) * pc.par.y * (0.05 + tw);
    } else if (kind == KIND_DRIP) {
        c = amb * 1.6 + sun * 0.4;
    } else {
        c = vec3(0.86, 0.90, 0.95) * (amb + sun * 0.55);
    }

    // ---- now and a frame ago
    P = to_view(rel);
    prel = rel + u.dcam.xyz - move;
    vec3 Q = vec3(dot(u.pview[0].xyz, prel), dot(u.pview[1].xyz, prel), dot(u.pview[2].xyz, prel));
    if (P.z > -0.05) { gone(); return; }
    vec2 ndc = vec2(u.proj.x * P.x, -u.proj.y * P.y) / -P.z;
    vec2 pndc = Q.z < -0.05 ? vec2(u.jit.z * Q.x, -u.jit.w * Q.y) / -Q.z : ndc;
    o_mv = (pndc - ndc) * 0.5 * u.size.xy;
    ndc += u.jit.xy * 2.0 * u.size.zw;
    gl_Position = vec4(ndc * -P.z, 0.0, -P.z);
    o_uv = uv;
    o_light = vec4(c, alpha);
    float soft = kind == KIND_FIREFLY ? 0.06 : kind == KIND_BUTTERFLY || kind == KIND_LEAF ? 0.03 : 0.05;
    o_a = vec4(float(kind) + (ember ? 0.5 : 0.0), z, e.y, soft);
    o_in = vec2(pc.par.z > 0.5 ? inside_share() : 0.0, sunlit);
}
