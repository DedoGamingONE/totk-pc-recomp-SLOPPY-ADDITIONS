// Full PBR material profile per 5-bit kind (0..31) + 3-bit gloss (0..7) packed in vk_matlayer.h.
// Shared by cel_off.glsl (direct + env + clearcoat + sheen + emissive) and ssrt_apply.comp (SSR reflectivity).
struct MatProfile {
    float rough;       // base GGX roughness
    float metallic;    // 0 dielectric, 1 metal
    float f0;          // dielectric F0 reflectance (head-on reflectivity)
    float coat;        // clearcoat layer strength (0..1)
    float coat_rough;  // clearcoat GGX roughness
    float sheen;       // grazing sheen / rim strength
    float sheen_pow;   // grazing tightness (2 = wide fur/velvet, 5 = narrow silk/rim)
    float sheen_tint;  // 0 = white rim (latex/glass/wet), 1 = albedo-tinted (silk/fur/scales)
    float diff_mul;    // diffuse multiplier (<1 for wet darkening)
    float emissive;    // self-lit glow boost
    float ssr;         // SSR reflectivity multiplier (0..1) for ssrt_apply.comp
    float sss_boost;   // extra warm diffuse wrap (bone/jade/skin)
};

float material_roughness(int mark, float original) {
    int gloss = mark & 7;
    if (gloss > 0) return mix(0.95, 0.12, float(gloss - 1) / 6.0);
    switch (mark >> 3) {
        case 1:  return 0.85; // cloth
        case 2:  return 0.55; // leather
        case 3:  return 0.35; // silk
        case 4:  return 0.30; // metal
        case 5:  return 0.92; // fur
        case 6:  return 0.60; // skin
        case 7:  return 0.60; // thin skin
        case 8:  return 0.42; // rubber
        case 9:  return 0.16; // latex
        case 10: return 0.28; // plastic
        case 11: return 0.08; // gem
        case 12: return 0.06; // glass
        case 13: return 0.28; // scales
        case 14: return 0.12; // wet
        case 15: return 0.94; // stone
        case 16: return 0.72; // bone
        case 17: return 0.50; // emissive
    }
    return original;
}

MatProfile material_profile(int mark, float original_rough, float original_metal) {
    float r = material_roughness(mark, original_rough);
    int kind = mark >> 3;
    // Default (keep = 0): preserve original roughness & metalness, neutral dielectric F0.
    MatProfile p = MatProfile(r, original_metal, 0.04, 0.0, 0.10, 0.0, 5.0, 0.0, 1.0, 0.0, 0.0, 0.0);
    switch (kind) {
        case 1:  // cloth: matte fabric with subtle micro-fuzz grazing lift
            p.metallic = 0.0; p.f0 = 0.022; p.sheen = 0.05; p.sheen_pow = 3.0; p.sheen_tint = 0.8; p.ssr = 0.0;
            break;
        case 2:  // leather: satin sheen with faint clearcoat polish
            p.metallic = 0.0; p.f0 = 0.042; p.coat = 0.18; p.coat_rough = 0.28; p.ssr = 0.20;
            break;
        case 3:  // silk: smooth fabric with narrow bright coloured grazing sheen
            p.metallic = 0.0; p.f0 = 0.035; p.sheen = 0.24; p.sheen_pow = 5.0; p.sheen_tint = 1.0; p.ssr = 0.12;
            break;
        case 4:  // metal: full metallic reflections
            p.metallic = 1.0; p.f0 = 0.04; p.ssr = 0.80;
            break;
        case 5:  // fur / velvet: very matte with wide soft coloured rim fuzz
            p.metallic = 0.0; p.f0 = 0.018; p.sheen = 0.16; p.sheen_pow = 2.0; p.sheen_tint = 1.0; p.ssr = 0.0;
            break;
        case 6:  // skin: handled by skin SSS + two-layer oil lobe in cel_off.glsl
        case 7:  // thin skin: skin + backlit translucency
            p.metallic = 0.0; p.f0 = 0.028; p.ssr = 0.0;
            break;
        case 8:  // rubber: matte-satin elastic dielectric
            p.metallic = 0.0; p.f0 = 0.045; p.ssr = 0.18;
            break;
        case 9:  // latex: tight mirror-glossy specular + strong clearcoat + crisp white rim
            p.metallic = 0.0; p.f0 = 0.055; p.coat = 0.85; p.coat_rough = 0.08;
            p.sheen = 0.18; p.sheen_pow = 5.0; p.sheen_tint = 0.0; p.diff_mul = 0.92; p.ssr = 0.82;
            break;
        case 10: // plastic: clean glossy synthetic dielectric with mild clearcoat
            p.metallic = 0.0; p.f0 = 0.048; p.coat = 0.35; p.coat_rough = 0.14; p.ssr = 0.45;
            break;
        case 11: // gem: high-IOR crystal reflectance + coloured sparkle rim + mirror coat
            p.metallic = 0.0; p.f0 = 0.14; p.coat = 0.90; p.coat_rough = 0.05;
            p.sheen = 0.30; p.sheen_pow = 5.0; p.sheen_tint = 0.50; p.ssr = 0.92;
            break;
        case 12: // glass: ultra-smooth pure-white Fresnel reflection + mirror coat
            p.metallic = 0.0; p.f0 = 0.06; p.coat = 1.0; p.coat_rough = 0.04;
            p.sheen = 0.35; p.sheen_pow = 5.0; p.sheen_tint = 0.0; p.ssr = 0.96;
            break;
        case 13: // scales: glossy chitin clearcoat + iridescent coloured grazing sheen
            p.metallic = 0.0; p.f0 = 0.05; p.coat = 0.65; p.coat_rough = 0.14;
            p.sheen = 0.20; p.sheen_pow = 4.0; p.sheen_tint = 1.0; p.ssr = 0.58;
            break;
        case 14: // wet: clearcoat water film + wet albedo darkening + crisp white rim
            p.metallic = 0.0; p.f0 = 0.048; p.coat = 0.95; p.coat_rough = 0.06;
            p.sheen = 0.22; p.sheen_pow = 5.0; p.sheen_tint = 0.0; p.diff_mul = 0.82; p.ssr = 0.88;
            break;
        case 15: // stone: dry matte rock, low reflectance
            p.metallic = 0.0; p.f0 = 0.025; p.ssr = 0.0;
            break;
        case 16: // bone: smooth organic ivory matte-satin with subtle warm subsurface wrap
            p.metallic = 0.0; p.f0 = 0.036; p.sss_boost = 0.12; p.ssr = 0.08;
            break;
        case 17: // emissive: self-lit glowing surface
            p.metallic = 0.0; p.f0 = 0.04; p.emissive = 0.85; p.ssr = 0.10;
            break;
    }
    return p;
}
