// vk_matlayer.h packs the kind above the five gloss bits. Level zero keeps the kind's own finish.
float material_roughness(int mark, float original) {
    int gloss = mark & 31;
    if (gloss > 0) return mix(0.95, 0.12, float(gloss - 1) / 30.0);
    switch (mark >> 5) {
        case 1: return 0.85; // cloth
        case 2: return 0.55; // leather
        case 3: return 0.35; // silk
        case 4: return 0.30; // metal
        case 5: return 0.92; // fur
        case 6: return 0.60; // skin
        case 7: return 0.60; // thin skin
    }
    return original;
}
