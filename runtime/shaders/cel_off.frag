#version 450
// Smooth PBR deferred composite shader used in place of TotK's cel-shaded deferred composite shaders
// (system_shading pre=0 type=0 behave=0/1/10/100/101/103) when TOTK_CEL_SHADING=0.
// Reads the character G-buffer, vertex ambient light (location 5 + tcb_1E), half-res shadow/local-light/fog
// targets and scene UBOs already bound for cel-shaded draws, replacing hard cel bands and cartoon rim
// highlights with smooth hemisphere ambient + Lambertian diffuse + GGX Cook-Torrance specular lighting.

layout(binding = 1) uniform sampler2D fp_t_tcb_A;         // G-buffer normal + smoothness/AO flags (handle 0xa)
layout(binding = 2) uniform sampler2D fp_t_tcb_10;        // full-res linear depth (handle 0x10)
layout(binding = 3) uniform sampler2D fp_t_tcb_12;        // half-res linear depth (handle 0x12)
layout(binding = 4) uniform sampler2D fp_t_tcb_2C;        // half-res shadow (.y), SSAO (.z), fog trans (.w) (handle 0x2c)
layout(binding = 5) uniform sampler2D fp_t_tcb_8;         // G-buffer albedo + metallic/SSS/alpha flags (handle 0x8)
layout(binding = 6) uniform sampler2D fp_t_tcb_28;        // half-res AO (.x), rim mask (.z), sun shadow vis (.w) (handle 0x28)
layout(binding = 7) uniform sampler2DArray fp_t_tcb_40;   // half-res local lights [0] (handle 0x40)
layout(binding = 8) uniform sampler2D fp_t_tcb_2A;        // half-res fog inscattering (handle 0x2a)
layout(binding = 9) uniform sampler2D fp_t_tcb_1E;        // environment/interior ambient tint mask (.z) (handle 0x1e)

layout(binding = 10, std140) uniform fp_c4  { vec4 m[4096]; } c4;    // camera / projection
layout(binding = 11, std140) uniform fp_c13 { vec4 m[4096]; } c13;   // shading params
layout(binding = 12, std140) uniform fp_c9  { vec4 m[4096]; } c9;    // sun / environment / fog

layout(location = 0) in vec4 in_ray;   // xy = full uv, zw = view ray xy
layout(location = 2) in vec4 in_half;  // xy = half-res pixel coords
layout(location = 4) in vec4 in_uv;    // zw = full uv
layout(location = 5) in vec4 in_amb;   // character hemisphere / cave / sky ambient light
layout(location = 0) out vec4 out_color;

void main() {
    vec2 uv_full = in_uv.zw;
    vec2 uv_pix  = in_ray.xy;

    vec4 gnorm = texture(fp_t_tcb_A, uv_full);
    float d_raw = textureGather(fp_t_tcb_10, uv_pix).w;
    vec4 d_half = textureGather(fp_t_tcb_12, uv_pix);

    // Decode view-space normal and baked character AO from G-buffer normal.xyz
    int nz_bits = int(trunc(gnorm.z * 255.0));
    float nx2y2 = dot(gnorm.xy, gnorm.xy);
    float root = sqrt(max(0.0, 1.0 - nx2y2));
    float sx = (nz_bits & 2) != 0 ? 2.0 : -2.0;
    float sy = (nz_bits & 1) != 0 ? 2.0 : -2.0;
    vec3 N = normalize(vec3(gnorm.x * root * sx, gnorm.y * root * sy, fma(nx2y2, -2.0, 1.0)));
    float char_ao = clamp(float(nz_bits & 224) * (1.0 / 112.0), 0.0, 1.0);

    // Reconstruct view-space position, unit view vector (camera -> surface), and world-up axis
    float z_lin = fma(d_raw, c4.m[16].x, c4.m[14].x);
    vec3 vpos = vec3(in_ray.z * (-z_lin), in_ray.w * (-z_lin), -z_lin);
    vec3 V = vpos * inversesqrt(max(dot(vpos, vpos), 1e-12));
    vec3 world_up = normalize(c4.m[12].xyz + vec3(0.0, 1e-6, 0.0));

    // Depth-aware bilateral upsample coordinates for half-res lighting/shadow/fog targets (matches var_0/var_15)
    float depth_scale = c4.m[16].x / max(z_lin * c4.m[17].y, 1e-6);
    float wx = abs(d_half.x - d_raw) * depth_scale * 10.0;
    float wy = abs(d_half.y - d_raw) * depth_scale * 10.0;
    float wz = abs(d_half.z - d_raw) * depth_scale * 10.0;
    float ww = abs(d_half.w - d_raw) * depth_scale * 10.0;
    float dx = wx - wz;
    float dy = ww - wy;
    vec2 frac_h = fract(in_half.xy);
    vec2 uv_half = uv_pix + 2.0 * vec2(
        (clamp(dx + dy + frac_h.x, 0.0, 1.0) - frac_h.x) * c4.m[18].z,
        (clamp(-dx + dy + frac_h.y, 0.0, 1.0) - frac_h.y) * c4.m[18].w
    );

    // Sample albedo, half-res shadow/AO, local lights, fog, and character ambient tint
    vec4 galb = texture(fp_t_tcb_8, uv_full);
    vec3 pre28 = texture(fp_t_tcb_28, uv_half).xzw;   // x = AO/shadow, y(=z) = rim mask, z(=w) = sun shadow vis
    vec3 pre2C = texture(fp_t_tcb_2C, uv_half).yzw;   // x(=y) = shadow mask, y(=z) = SSAO, z(=w) = fog trans
    vec3 pre_diff = texture(fp_t_tcb_40, vec3(uv_half, 0.0)).xyz;
    vec3 fog_in = texture(fp_t_tcb_2A, uv_half).xyz;
    float env_m = texture(fp_t_tcb_1E, uv_pix).z * c9.m[81].w;

    // Character sky / cave / interior ambient color (location 5 tinted by tcb_1E)
    vec3 amb = mix(in_amb.rgb, in_amb.rgb * c9.m[81].rgb, env_m);

    float ssao = pre2C.y;
    float fog_t = pre2C.z;

    // Smooth sun visibility (without TotK's hard `(x - 0.35) * 8.0` cel shadow step). tcb_2C.y is not a shadow mask:
    // it is the game's own half-size lighting of the pixel for the cel look (the sun's angle on the surface, shadows
    // and, on hair, the hair's highlight), blurred through a quarter-size copy. Multiplied into the sun it squared the
    // sun's angle, which this shader takes from the full-size normal, and printed the blur on the surface as soft dark
    // smudges. The shadows are in tcb_28.w. Of the term only its dark end stays, as a guard where it says that no sun
    // reaches the pixel at all.
    float sun_vis = clamp(min(pre28.z, pre28.x * c13.m[33].z), 0.0, 1.0) * smoothstep(0.0, 0.10, pre2C.x);

    // Direct sun vectors
    float sun_scale = c13.m[2].w;
    vec3 L_raw = c9.m[4].xyz;
    vec3 L_scaled = L_raw * sun_scale;
    float NdotL_raw = dot(N, -L_scaled);
    float NdotL = clamp(NdotL_raw, 0.0, 1.0);
    float NdotV = clamp(dot(N, -V), 0.0, 1.0);

    vec3 H_raw = V + L_raw;
    vec3 H = H_raw * inversesqrt(max(dot(H_raw, H_raw), 1e-12)) * sun_scale;
    float NdotH = clamp(dot(N, -H), 0.0, 1.0);
    float NdotH2 = NdotH * NdotH;
    float LdotH = clamp(dot(L_scaled, H), 0.0, 1.0);

    // Metallic & subsurface from G-buffer albedo.w
    int aw_bits = int(trunc(galb.w * 255.0));
    float m_val = float(aw_bits & 248) * (1.0 / 248.0);
    float is_sss = float(aw_bits & 2) * 0.5;
    float sss = m_val * is_sss;
    float metallic = m_val * (1.0 - is_sss);
    float one_minus_m = 1.0 - metallic;

    // Material type of this draw. The game draws the character composite once per material type, each draw at its
    // own depth with an equal test against a depth copy that holds the pixel's type, so the fragment depth names the
    // type: depth * 255 = 8 * type + 127.5 (measured on 1.2.1 on the ZGW player model: 8 to 10 cloth, wood and metals, hair 11,
    // skin 12, eyes 13). A depth outside that row (a draw without the type test) leaves all three flags clear and the
    // shading falls back to what the G-buffer alone tells.
    float type_f = (gl_FragCoord.z * 255.0 - 127.5) * 0.125;
    float hair = abs(type_f - 11.0) < 0.3 ? 1.0 : 0.0;
    float skin_type = abs(type_f - 12.0) < 0.3 ? 1.0 : 0.0;
    float typed = (type_f > 7.7 && type_f < 13.3) ? 1.0 : 0.0;

    // Roughness from G-buffer normal.w (bits 2..7 = smoothness)
    int nw_bits = int(trunc(gnorm.w * 255.0));
    float rough = clamp(fma(float(nw_bits & 252), -0.004, 1.0), 0.08, 1.0);
    // The character smoothness channel carries painted highlight strokes. On
    // unmarked dielectrics these turn into stripes in both GGX and the grazing
    // environment reflection. Use a satin response and keep tagged materials'
    // original smoothness, including metal trim and subsurface materials. Full smoothness (252) is the eyes' (and
    // nails'): no stroke reaches it on ZGW's or the game's skin, so it keeps its gloss and the eyes stay wet.
    if (m_val == 0.0 && is_sss == 0.0 && (nw_bits & 252) != 252) rough = 0.78;
    // Hair carries the eyes' full smoothness, which as a mirror makes it look like moulded plastic. Its gloss comes
    // from the strand highlights below instead; what is left of the plain lobe is broad. Skin gets the soft, wide
    // sheen of real skin in place of the satin of cloth.
    if (hair > 0.0) rough = 0.45;
    else if (skin_type > 0.0 && (nw_bits & 252) != 252) rough = 0.60;
    float a = clamp(rough * rough + 0.01, 0.0, 1.0);
    float a2 = a * a;
    float k = rough * 0.5 + 0.5;
    k = k * k * 0.5;
    float d_denom = fma(NdotH2, a2, -NdotH2) + 1.0;
    float g_v = fma(NdotV, d_denom * (1.0 - k), d_denom * k);
    float g_l = fma(NdotL, d_denom * (1.0 - k), d_denom * k);

    // Smooth 3D hemisphere ambient lighting (preserves cave/shadow exposure with smooth form shading)
    float hemi = dot(N, world_up) * 0.5 + 0.5;
    float amb_ao = mix(0.65, 1.0, char_ao) * mix(0.75, 1.0, clamp(pre28.x, 0.0, 1.0));
    vec3 amb_diff = amb * mix(0.68, 1.32, hemi) * amb_ao;

    // Skin: the game marks no character skin as subsurface (a frame dump of Zelda: skin albedo.a is 4 or 5), so skin is
    // found by colour among the unmarked pixels: linear albedo with green/red below about 0.6 and blue/red below about
    // 0.55 (skin measures 0.47 and 0.24; blonde hair 0.75, eyebrows 0.83 stay out). Full smoothness (eyes) stays out.
    float plain = (m_val == 0.0 && is_sss == 0.0 && (nw_bits & 252) != 252) ? 1.0 : 0.0;
    float g_r = galb.g / max(galb.r, 1e-4);
    float b_r = galb.b / max(galb.r, 1e-4);
    float skin = plain * (1.0 - smoothstep(0.56, 0.66, g_r)) * (1.0 - smoothstep(0.50, 0.60, b_r)) *
                 smoothstep(0.02, 0.05, galb.r);
    // With the draw's type known, the type decides: skin of any colour counts, cloth of a skin colour does not.
    skin = mix(skin, skin_type * plain, typed);

    // Smooth direct Lambertian diffuse (with subtle sunlit subsurface wrap on skin/cloth). On skin the sun wraps
    // past the terminator (light scattered under the surface, wrap 0.4) and the wrapped part is tinted red, as the
    // scattered light of skin is.
    float sss_wrap = sss * 0.18;
    const float SKIN_WRAP = 0.4;
    float wrap_l = clamp((NdotL_raw + SKIN_WRAP) / (1.0 + SKIN_WRAP), 0.0, 1.0);
    // Hair is a volume of strands, not a shell: the sun reaches a little past the terminator (wrap 0.3).
    const float HAIR_WRAP = 0.3;
    float wrap_h = clamp((NdotL_raw + HAIR_WRAP) / (1.0 + HAIR_WRAP), 0.0, 1.0);
    float n_l = mix(mix(NdotL, wrap_l, skin), wrap_h, hair);
    float ao_d = mix(0.40, 1.0, char_ao);
    float diff_term = sun_vis * n_l * ao_d;
    float diff_sun = diff_term + (1.0 - diff_term) * sss_wrap * sun_vis;
    // the scattered band, wrap minus plain Lambert, shifted toward red: green and blue lose part of it
    float band = skin * sun_vis * ao_d * max(wrap_l - NdotL, 0.0);
    vec3 diff_sun_rgb = vec3(diff_sun) - band * vec3(0.0, 0.55, 0.70);

    // Smooth GGX direct specular with Schlick Fresnel
    float one_m_lh = 1.0 - LdotH;
    float f5 = one_m_lh * one_m_lh;
    f5 = f5 * f5 * one_m_lh;
    float sun_s4 = sun_scale * sun_scale;
    sun_s4 = sun_s4 * sun_s4;
    float spec_vis = sun_vis * c13.m[1].x * (1.0 - sss);
    float ggx = (NdotL * spec_vis * sun_s4) * a2 / max(g_v * g_l, 1e-6);

    vec3 F0 = mix(vec3(0.04), galb.rgb, metallic);
    F0 = mix(F0, vec3(0.028), skin);
    vec3 F = mix(F0, vec3(1.0), f5);
    vec3 sun_col = c9.m[5].rgb * c13.m[0].rgb;

    // Smooth hemisphere environment specular (gives metallic trim, armor & weapons smooth IBL in caves/shadows)
    vec3 R = reflect(V, N);
    float refl_hemi = dot(R, world_up) * 0.5 + 0.5;
    float one_m_nv = 1.0 - NdotV;
    float fv5 = one_m_nv * one_m_nv;
    fv5 = fv5 * fv5 * one_m_nv;
    vec3 F_env = F0 + (max(vec3(1.0 - rough), F0) - F0) * fv5;
    vec3 env_spec = F_env * amb * mix(0.55, 1.50, refl_hemi) * (1.0 - rough * 0.50) * amb_ao;

    // Skin: where the model's baked occlusion darkens the ambient light (nostrils, under the chin, between fingers),
    // the light that is left has bounced off skin and is warmer.
    float skin_occ = skin * (1.0 - char_ao);
    amb_diff *= mix(vec3(1.0), vec3(1.0, 0.80, 0.72), skin_occ);

    // Hair: strand highlights (Kajiya-Kay, two lobes after Scheuermann). A strand reflects light into a cone around
    // its own direction, so the highlight is a band across the strands, not a spot. The G-buffer has no tangent; the
    // strands are taken to hang down the head along the surface (world down projected onto the surface), which holds
    // for the sides and back of a head. On the crown, where that direction is undefined, the band fades out and the
    // broad plain lobe stays. Lobe 1 is the light's colour and narrow, shifted toward the tip; lobe 2 is wider, takes
    // the hair's colour and is shifted toward the root.
    vec3 hair_spec = vec3(0.0);
    float aniso = 0.0;
    if (hair > 0.0) {
        vec3 t0 = N * dot(N, world_up) - world_up;
        float tl = length(t0);
        vec3 T = t0 / max(tl, 1e-4);
        aniso = smoothstep(0.20, 0.60, tl);
        vec3 Hn = -H_raw * inversesqrt(max(dot(H_raw, H_raw), 1e-12));
        vec3 T1 = normalize(T - N * 0.10);
        vec3 T2 = normalize(T + N * 0.14);
        float th1 = dot(T1, Hn), th2 = dot(T2, Hn);
        float k1 = smoothstep(-1.0, 0.0, th1) * pow(sqrt(max(1.0 - th1 * th1, 0.0)), 100.0);
        float k2 = smoothstep(-1.0, 0.0, th2) * pow(sqrt(max(1.0 - th2 * th2, 0.0)), 16.0);
        vec3 tint = sqrt(clamp(galb.rgb, 0.0, 1.0));
        float lit_side = smoothstep(-0.15, 0.35, NdotL_raw) * sun_vis * mix(0.5, 1.0, char_ao) * clamp(sun_scale, 0.0, 1.0);
        hair_spec = (0.40 * k1 + 0.70 * k2 * tint) * sun_col * lit_side;
        // The same band from the sky's light, which comes from above: it keeps hair from going flat in shade.
        vec3 Ha_raw = world_up - V;
        vec3 Ha = Ha_raw * inversesqrt(max(dot(Ha_raw, Ha_raw), 1e-12));
        float tha = dot(T2, Ha);
        float ka = pow(sqrt(max(1.0 - tha * tha, 0.0)), 8.0);
        hair_spec += 0.50 * ka * tint * amb * amb_ao * clamp(hemi * 1.4, 0.0, 1.0);
        // Light from behind shines through the thin edge of the hair.
        float back = clamp(dot(L_scaled, -V), 0.0, 1.0);
        back *= back; back *= back;
        float edge = one_m_nv * one_m_nv;
        hair_spec += 0.35 * back * edge * tint * sun_col * sun_vis;
        hair_spec *= aniso;
        // The sheen the folds of the hair catch at a glancing angle stays, but it takes the hair's colour: a white
        // film over the colour is what reads as plastic. The plain sun lobe stays only where the strands have no
        // direction.
        env_spec *= 0.75 * tint;
        ggx *= 1.0 - aniso;
    }

    vec3 diff_light = (amb_diff + diff_sun_rgb * sun_col + pre_diff) * one_minus_m;
    vec3 spec_light = (0.25 * ggx) * F * sun_col + env_spec + hair_spec;
    vec3 lit = (galb.rgb * diff_light + spec_light) * fog_t + fog_in;

    // Height/exposure fade & shadow saturation curve (exact match to var_0 / var_15)
    float world_y = dot(vpos, c4.m[12].xyz) + c4.m[12].w;
    float h_fade = clamp(fma(world_y, c9.m[47].x, c9.m[47].y), 0.0, 1.0);
    float ssao_b = fma(ssao, 0.5, 0.5);
    float exp_mul = fma(fma(h_fade, c9.m[47].z, -h_fade), ssao_b, ssao_b);
    float sat = fma(ssao, 0.8, 0.2);
    float cmax = max(lit.z, max(lit.x, lit.y));
    float cmax2 = cmax * cmax;
    vec3 final_rgb = exp_mul * fma(lit - cmax2, vec3(sat), vec3(cmax2));

    float alpha = float(aw_bits & 1) * fog_t * fog_t;
    out_color = vec4(final_rgb, alpha);
}
