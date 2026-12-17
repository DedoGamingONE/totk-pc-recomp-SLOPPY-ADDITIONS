#version 450
// Hardware ray-traced sun shadows inside the game's own sunlight term (runtime/vk_hwrt.c sunlight_apply).
//
// The game's half-size lighting pass writes the sun's visibility from the shadow maps into the alpha of its first
// target (1 in the sun, 0 in shadow and underground), and the lighting composite multiplies only the direct sunlight
// by it (shaders/cel_off.frag, our copy of that composite, reads it as fp_t_tcb_28.w). This pass draws over that target
// with only alpha written and a MIN blend, so the composite reads min(shadow map, ray-traced visibility): the rays add
// shadows the shadow maps miss and never lift one the game drew. Where the trace has nothing to say (the sky, beyond
// its range, faces turned from the sun) it gives 1 and the game's value stands. Ambient light, fog and glow are not
// touched, which darkening the finished colour could not avoid. Both images are half the scene's size on one grid
// (the trace reads the full-size pixel at twice its own).
//
// The signal is filtered with the 5x5 depth-aware Gaussian of hwrt_denoise.comp: a few rays a pixel are too few to
// hand the composite as they are, also after the temporal pass (hwrt_temporal.comp), which leaves a new surface point
// with its first frame's rays.
layout(binding = 0) uniform sampler2D u_rt;      // half-size signal: r = sun visibility (accumulated when the temporal pass ran)
layout(binding = 1) uniform sampler2D u_depth;   // full-size R32F linear depth, 0 at the near plane and 1 at the far plane

layout(push_constant) uniform HwrtSunlightPC {
    vec4 p;   // x: strength (0..1), y: test view, z: signal width - 1, w: signal height - 1
    vec4 q;   // x: far plane, y: depth width - 1, z: depth height - 1, w: near plane (metres)
} pc;

layout(location = 0) out vec4 o_col;

// The view distance of a linear depth value (hwrt_trace.comp lin_z)
float lin_z(float d) { return d * (pc.q.x - pc.q.w) + pc.q.w; }

void main() {
    ivec2 hlim = ivec2(pc.p.zw);
    ivec2 flim = ivec2(pc.q.yz);
    ivec2 hc = min(ivec2(gl_FragCoord.xy), hlim);
    float d0 = texelFetch(u_depth, min(hc * 2, flim), 0).x;
    float vis = 1.0;
    if (d0 > 0.0 && d0 < 0.999) {
        float z0 = lin_z(d0);
        float inv_dz = 1.0 / (z0 * 0.022 + 0.035);
        const float gw[3] = float[3](1.0, 0.6065, 0.1353);
        float acc = 0.0, wsum = 0.0;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                ivec2 q = clamp(hc + ivec2(dx, dy), ivec2(0), hlim);
                float dq = texelFetch(u_depth, min(q * 2, flim), 0).x;
                float dz = (dq > 0.0 && dq < 0.999) ? abs(lin_z(dq) - z0) * inv_dz : 12.0;
                float w = gw[abs(dx)] * gw[abs(dy)] * exp(-dz * dz * 2.5);
                acc += texelFetch(u_rt, q, 0).r * w;
                wsum += w;
            }
        }
        vis = wsum > 1e-4 ? clamp(acc / wsum, 0.0, 1.0) : 1.0;
    }
    vis = mix(1.0, vis, clamp(pc.p.x, 0.0, 1.0));
    // Test view 22 takes the sun away everywhere, the check that this alpha is the term the composite lights with: the
    // picture keeps its ambient light and loses every sunlit highlight.
    if (int(pc.p.y + 0.5) == 22) vis = 0.0;
    o_col = vec4(0.0, 0.0, 0.0, vis);
}
