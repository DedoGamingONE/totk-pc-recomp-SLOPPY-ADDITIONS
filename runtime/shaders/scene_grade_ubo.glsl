// The colour grade's parameter block, its tone steps and helpers, shared by scene_grade.comp, scene_auto.comp and
// scene_bloom_blur.comp. vk_color_grade.c fills the matching GradeUBO struct, one copy per dispatch.

layout(set = 0, binding = 3, std140) uniform GradeUBO {
    ivec4 size_flags;   // xy = width, height; z = flags (bit0=lut_on, bit1=tetrahedral, bit2=mono, bit3=clarity_on,
                        // bit4=auto colour on, bit5=bloom on, bit6=colour ranges on, bit7=split toning on); w = lut_size
    vec4 tone0;         // x = black_pt (-0.1..0.2), y = white_pt (0.8..1.1), z = contrast (0.5..2.0), w = pivot (0.3..0.7)
    vec4 tone1;         // x = shadows (-0.5..0.5), y = highlights (-0.5..0.5), z = scurve (0..1), w = gamma (0.5..2.0)
    vec4 col0;          // x = brightness (-0.3..0.3), y = saturation (0..2), z = vibrance (-1..1), w = hue_rad
    vec4 col1;          // x = temp (-0.5..0.5), y = tint (-0.5..0.5), z = lut_strength (0..1), w = clarity_strength (0..1)
    vec4 gain_cl;       // xyz = rgb_gain (0.8..1.2), w = clarity_radius (1..8)
    vec4 lut_dom;       // xyz = domain_min, w = clarity_thresh (0..0.2)
    vec4 lut_inv;       // xyz = 1.0 / (domain_max - domain_min), w = OkLab chroma scale (0..2)
    vec4 film;          // x = vignette, y = film grain, z = chromatic aberration (each 0..1), w = frame number
    vec4 autoc;         // x = auto black, y = auto white, z = auto midtones (each 0..1), w = how far the measured state
                        // moves toward this frame's measurement (scene_auto.comp; 1 = at once)
    vec4 bloom;         // x = mix (0..1), y = threshold (0..1), z = blur sigma in pixels of the bloom image,
                        // w = which job (0 = grade, 1 = bloom source, 2 = horizontal blur, 3 = vertical blur)
    vec4 extra;         // x = clarity limit (0.01..0.18), yz = bloom image size in pixels, w = fade (0..1)
    vec4 split_sh;      // xyz = split toning's shadow tint as an offset without brightness, w = balance exponent
    vec4 split_hi;      // xyz = its highlight tint, w unused
    vec4 band_sat;      // chroma scale (0..2) of the red, yellow, green and cyan range
    vec4 band_hue;      // hue turn (radians) of the same four
    vec4 band_rest;     // blue and magenta: xy = chroma scale, zw = hue turn
} u;

// The automatic colour correction's state (scene_auto.comp writes it, scene_grade.comp reads it): the darkest and the
// brightest colour of the picture after the tone steps, per channel, and the average colour of its near-grey
// midtones, all display-encoded, eased from frame to frame. valid.x is 0 until the first measurement.
layout(set = 0, binding = 4, std430) buffer AutoState {
    vec4 dark;
    vec4 bright;
    vec4 mid;
    vec4 valid;
} st;

const vec3 REC709 = vec3(0.2126, 0.7152, 0.0722);

vec3 lin_to_srgb(vec3 c) {
    vec3 a = max(c, vec3(0.0));
    vec3 lo = a * 12.92;
    vec3 hi = 1.055 * pow(a, vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, lessThanEqual(a, vec3(0.0031308)));
}

vec3 srgb_to_lin(vec3 c) {
    vec3 a = max(c, vec3(0.0));
    vec3 lo = a / 12.92;
    vec3 hi = pow((a + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, lessThanEqual(a, vec3(0.04045)));
}

// Steps 2-6 of the grade on a display-encoded colour: black/white levels, contrast around the pivot, shadows and
// highlights, S-curve, brightness and gamma. scene_auto.comp measures the picture after them.
vec3 grade_tone(vec3 c) {
    // 2. Black / White levels
    float bp = u.tone0.x, wp = u.tone0.y;
    if (bp != 0.0 || wp != 1.0)
        c = (c - bp) / max(wp - bp, 0.05);

    // 3. Contrast around pivot
    float cont = u.tone0.z, piv = u.tone0.w;
    if (cont != 1.0)
        c = (c - piv) * cont + piv;

    // 4. Shadows / Highlights (smooth luma-masked lifts/compression)
    float sh = u.tone1.x, hi = u.tone1.y;
    if (sh != 0.0 || hi != 0.0) {
        float l = clamp(dot(c, REC709), 0.0, 1.0);
        float w_sh = (1.0 - l) * (1.0 - l);
        float w_hi = l * l;
        float delta = sh * 0.45 * w_sh + hi * 0.45 * w_hi;
        c += vec3(delta) * smoothstep(0.0, 0.04, l + 0.04);
    }

    // 5. S-curve (Hermite smoothstep blend in [0..1])
    float sc = u.tone1.z;
    if (sc > 0.0) {
        vec3 cl = clamp(c, 0.0, 1.0);
        vec3 s = cl * cl * (3.0 - 2.0 * cl);
        c = mix(c, s, sc * 0.75);
    }

    // 6. Legacy brightness & gamma
    float br = u.col0.x, gm = u.tone1.w;
    if (br != 0.0) c += vec3(br);
    c = max(c, vec3(0.0));
    if (gm != 1.0) c = pow(c, vec3(gm));
    return c;
}
