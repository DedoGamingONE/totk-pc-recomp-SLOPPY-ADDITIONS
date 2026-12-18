#version 450
// Ray-traced sky visibility inside the game's own ambient light (runtime/vk_hwrt.c skylight_apply).
//
// The game's half-size lighting pass writes the diffuse light that is not the sun's into layer 0 of its third target
// (R11G11B10F): its ambient light plus the diffuse light of its own lamps, torches and glowing things, both times a
// factor of the surface's baked occlusion. The lighting composite multiplies that sum by the surface colour and adds
// the sunlight, the reflections and the fog. Read from the game's shaders in a frame dump (2026-12-17):
//
//   target 2 = k * (ambient + lamps)
//   ambient  = the environment cube's diffuse light near the camera, a sky-to-ground blend by the normal far away,
//              tinted where the game marks an interior
//   lamps    = the quarter-size image the game renders its own lights into, picked by depth
//   k        = 0.1 + 0.9 * the baked occlusion in the G-buffer normal target's blue bits, through the game's curve
//
// This pass draws over that target with the blend new = old * v + k * lamps * (1 - v), v being the share of the sky
// the rays found (hwrt_trace.comp sky_visibility) over the camera's own share, taken to the strength of hwrt_sky.
// That is k * (ambient * v + lamps):
// a place the sky does not reach loses ambient light and keeps its lamp light, the sunlight (hwrt_sunlight.frag has
// that term), the reflections and the fog. The lamps and k are rebuilt here from the same inputs and differ a little
// from the game's own at depth edges, which shows only where a lamp lights a place with no sky.
//
// Characters are left alone: the game lights them through another path (their ambient light comes with their own
// draws in the composite), and this target holds only lamp light at their pixels.
layout(binding = 0) uniform sampler2D u_rt;       // half-size signal: b = sky visibility (accumulated when the temporal pass ran)
layout(binding = 1) uniform sampler2D u_depth;    // full-size R32F linear depth, 0 at the near plane and 1 at the far plane
layout(binding = 2) uniform sampler2D u_lamps;    // quarter-size: the diffuse light of the game's own lights (pc.r.x)
layout(binding = 3) uniform sampler2D u_normal;   // full-size G-buffer normal target: b holds the baked occlusion (pc.r.y)
layout(binding = 4) uniform sampler2D u_class;    // full-size G-buffer object classes (pc.r.z)

layout(push_constant) uniform HwrtSkylightPC {
    vec4 p;   // x: strength (0..1), y: test view, z: signal width - 1, w: signal height - 1
    vec4 q;   // x: far plane, y: depth width - 1, z: depth height - 1, w: near plane (metres)
    vec4 r;   // x: 1 with the lamp image bound, y: 1 with the normal target bound, z: 1 with the object classes bound,
              // w: the share of the sky the camera itself sees (0..1)
    vec4 c;   // the game's curve for the baked occlusion (its block c13, row 49): x blend, y scale, z power, w offset
} pc;

layout(location = 0) out vec4 o_col;

// The view distance of a linear depth value (hwrt_trace.comp lin_z)
float lin_z(float d) { return d * (pc.q.x - pc.q.w) + pc.q.w; }

// The lamp light at this pixel from the quarter-size image: its four nearest texels, each weighted by how close its
// depth is to the pixel's, so a lit wall does not spill onto what stands in front of it. The game picks its sample by
// depth too; plain bilinear when no texel is near in depth.
vec3 lamps_at(vec2 uv, float z0, ivec2 flim) {
    ivec2 qsize = textureSize(u_lamps, 0);
    vec2 t = uv * vec2(qsize) - 0.5;
    ivec2 base = ivec2(floor(t));
    vec2 f = t - vec2(base);
    float inv_dz = 1.0 / (z0 * 0.03 + 0.05);
    vec3 acc = vec3(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 4; i++) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 q = clamp(base + o, ivec2(0), qsize - 1);
        // The depth at the middle of the quarter-size texel
        vec2 quv = (vec2(q) + 0.5) / vec2(qsize);
        float dq = texelFetch(u_depth, min(ivec2(quv * vec2(flim + 1)), flim), 0).x;
        float dz = (dq > 0.0 && dq < 0.999) ? abs(lin_z(dq) - z0) * inv_dz : 12.0;
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) * exp(-dz * dz);
        acc += texelFetch(u_lamps, q, 0).rgb * w;
        wsum += w;
    }
    return wsum > 1e-3 ? acc / wsum : textureLod(u_lamps, uv, 0.0).rgb;
}

void main() {
    ivec2 hlim = ivec2(pc.p.zw);
    ivec2 flim = ivec2(pc.q.yz);
    ivec2 hc = min(ivec2(gl_FragCoord.xy), hlim);
    ivec2 fp = min(hc * 2, flim);
    float d0 = texelFetch(u_depth, fp, 0).x;
    // The sky, and a character: unchanged (new = old * 1 + 0)
    o_col = vec4(0.0, 0.0, 0.0, 1.0);
    if (d0 <= 0.0 || d0 >= 0.999) return;
    if (pc.r.z > 0.5) {
        int cls = int(texelFetch(u_class, fp, 0).g * 255.0 + 0.5);
        if (cls == 125 || cls == 253) return;
    }
    float z0 = lin_z(d0);
    // The 5x5 depth-aware Gaussian of hwrt_sunlight.frag: four rays a pixel are too few to hand on as they are
    float inv_dz = 1.0 / (z0 * 0.022 + 0.035);
    const float gw[3] = float[3](1.0, 0.6065, 0.1353);
    float acc = 0.0, wsum = 0.0;
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            ivec2 q = clamp(hc + ivec2(dx, dy), ivec2(0), hlim);
            float dq = texelFetch(u_depth, min(q * 2, flim), 0).x;
            float dz = (dq > 0.0 && dq < 0.999) ? abs(lin_z(dq) - z0) * inv_dz : 12.0;
            float w = gw[abs(dx)] * gw[abs(dy)] * exp(-dz * dz * 2.5);
            acc += texelFetch(u_rt, q, 0).b * w;
            wsum += w;
        }
    }
    float vis = wsum > 1e-4 ? clamp(acc / wsum, 0.0, 1.0) : 1.0;
    // Against the camera's own share of the sky: the game's ambient light near the camera is what its probe of the
    // surroundings measured around Link (far away a plain sky-to-ground blend takes over), so indoors or in a cave
    // it is dim already, and a surface that sees as little sky as the camera, a few metres from Link, keeps it.
    // What loses light is a place that sees less sky than the camera: the cave seen from outside, the ground under
    // an overhang. Nothing gains light. The floor keeps a camera in the dark from dividing by nothing.
    vis = clamp(vis / max(pc.r.w, 0.15), 0.0, 1.0);
    vis = mix(1.0, vis, clamp(pc.p.x, 0.0, 1.0));
    // Test view 24 takes the ambient light away everywhere, the check that this target is the term the composite
    // lights with and that the lamps are rebuilt right: the picture keeps the sun, the lamps, the reflections and the
    // fog.
    if (int(pc.p.y + 0.5) == 24) vis = 0.0;
    if (vis >= 0.999) return;

    vec3 lamps = vec3(0.0);
    if (pc.r.x > 0.5) {
        vec2 uv = (vec2(hc) + 0.5) / vec2(hlim + 1);
        lamps = max(lamps_at(uv, z0, flim), vec3(0.0));
        // The game's factor on this target: the baked occlusion through the curve its block c13 gives (0.05, 1.75,
        // 2, 0 in a village by day and 0.86, 1.75, 2, 0 in the Lightning Temple); the 0.9 and 0.1 are the lighting
        // shader's own.
        float k = 1.0;
        if (pc.r.y > 0.5) {
            float s = float(int(texelFetch(u_normal, fp, 0).b * 255.0 + 0.5) & 252) / 252.0;
            s *= s;
            k = 0.1 + 0.9 * mix(pow(s, pc.c.z), clamp(s * pc.c.y + pc.c.w, 0.0, 1.0), pc.c.x);
        }
        lamps *= k;
    }
    o_col = vec4(lamps * (1.0 - vis), vis);
}
