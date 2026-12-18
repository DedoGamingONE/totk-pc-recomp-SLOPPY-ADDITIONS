// The rays every hardware ray tracing shader shoots: what counts as a hit in the captured scene (the alpha cutout,
// ground cover, the static cells outside the picture), the first hit and the any-hit visibility ray built on it, and
// the small helpers around them. Included by hwrt_trace.comp and hwrt_probe_trace.comp.
//
// The including shader declares the scene's resources under these names, at whatever set and binding it uses:
//   u_tlas (accelerationStructureEXT), u_uv (RtUv: vec4 u[] per vertex, xy UV0, zw octahedral face normal),
//   u_meta (TriMeta: uint m[] per triangle, valid | flags << 1 | material id << 8), u_stats (RtStats, the counters
//   of the collect paths), u_tex[4096] with u_draw (the material heap and its per-draw records, vk_rt_mat.c)
// and defines, before the #include, how to reach the frame's values:
//   RT_VROW0, RT_VROW1, RT_VROW2  vec4: the camera block's view rows (world to view). Only their xyz, the rotation,
//                                 is used: the scene has the camera at its origin, so a point of it goes to view
//                                 space without the rows' translation
//   RT_PX, RT_PY                  float: the projection's scales
//   RT_COVER_CASTS                bool: ground cover casts like any other triangle
//   RT_HAS_CELLS                  bool: the TLAS holds static cells this frame
//   RT_REC_BASE                   uint: where this frame's per-draw records start in u_draw

#define RT_MAT_META_MAX 16384u
#define RT_DRAW_ALPHA_BIT 8u
#define RT_TRI_COVER_BIT 32u

const float PI = 3.14159265359;

void build_basis(vec3 n, out vec3 t, out vec3 b) {
    vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

// A camera-relative world point back to full-res texture coordinates: the exact inverse of view_pos() above, through this
// frame's view rows. Returns false when no screen position exists (behind the eye plane or outside the frame).
// The rows' translation is left out: it is minus the camera's own position turned into view space, and P already has
// that position taken off. Adding it tested P as if it were a world point, which lies near the world's origin and so
// kilometres from the camera: everything counted as in view while the camera faced the origin, nothing otherwise.
bool world_to_uv(vec3 P, out vec2 uv) {
    vec3 v = vec3(dot(RT_VROW0.xyz, P), dot(RT_VROW1.xyz, P), dot(RT_VROW2.xyz, P));
    if (v.z > -0.2) return false;
    float z = -v.z;
    vec2 ndc = vec2(v.x * RT_PX / z, -v.y * RT_PY / z);
    uv = ndc * 0.5 + 0.5;
    return all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
}

// The alpha cutout for a triangle of the live frame: true to confirm the candidate (opaque), false to ignore it and let
// the ray continue.
bool alpha_keeps(uint tri, vec2 bc, bool cutout, bool collect) {
    uint meta = u_meta.m[tri];
    if ((meta & 1u) == 0u) return true;                       // a free NaN slot: leave the old behaviour
    if ((meta & RT_TRI_COVER_BIT) != 0u && !RT_COVER_CASTS) return false;   // ground cover casts nothing
    if (!cutout) return true;
    if ((meta & RT_DRAW_ALPHA_BIT) == 0u) return true;        // the draw cannot discard
    if (collect) atomicAdd(u_stats.alpha_meta, 1u);
    uint mat = (meta >> 8) & 0xFFFFu;
    uint base = RT_REC_BASE;
    uvec4 dm = u_draw.d[base + (mat & (RT_MAT_META_MAX - 1u))];
    if ((dm.y & 1u) == 0u || dm.x >= 4096u) {
        if (collect) atomicAdd(u_stats.alpha_noslot, 1u);
        return true;                                          // no cutout for this draw
    }
    if (collect) atomicAdd(u_stats.alpha_slot, 1u);
    vec4 a0 = u_uv.u[tri * 3u + 0u];
    vec4 a1 = u_uv.u[tri * 3u + 1u];
    vec4 a2 = u_uv.u[tri * 3u + 2u];
    vec2 uv = a0.xy * (1.0 - bc.x - bc.y) + a1.xy * bc.x + a2.xy * bc.y;
    float a = texture(u_tex[nonuniformEXT(dm.x)], uv).a;
    if (collect) atomicAdd(u_stats.alpha_tested, 1u);
    if (a < uintBitsToFloat(dm.z)) {
        if (collect) atomicAdd(u_stats.alpha_cut, 1u);
        return false;
    }
    if (collect) atomicAdd(u_stats.confirmed, 1u);
    return true;
}

// Does a candidate count as a hit? hit: where the ray meets it, camera-relative. rayQueryEXT cannot be passed to a
// function (it is not an l-value), so the candidate's identity arrives as values read at the call site.
bool keeps_hit(uint inst, uint tri, vec2 bc, vec3 hit, bool cutout, bool collect) {
    if (inst != 0u) {
        vec2 uv;
        return !world_to_uv(hit, uv);
    }
    return alpha_keeps(tri, bc, cutout, collect);
}

// Whether a triangle of the live frame shows the same from both sides: ground cover, and what a draw cuts out of a
// texture (leaf cards, fences, hair). A draw that can discard without such a texture is a closed surface seen from
// outside, like any other: the terrain's shader discards, and its underside is the inside of the ground.
bool tri_two_sided(uint tri) {
    uint meta = u_meta.m[tri];
    if ((meta & RT_TRI_COVER_BIT) != 0u) return true;
    if ((meta & RT_DRAW_ALPHA_BIT) == 0u) return false;
    uvec4 dm = u_draw.d[RT_REC_BASE + ((meta >> 8) & (RT_MAT_META_MAX - 1u))];
    return (dm.y & 1u) != 0u && dm.x < 4096u;
}

// TLAS instance masks (vk_rt_scene.c): the live frame, the static cells.
#define MASK_LIVE  0x01u
#define MASK_CELLS 0x02u
#define MASK_ALL   0xFFu

// The first hit along a ray under those rules; false when it reaches nothing. mask chooses the instances. inst is 0
// for the live frame, in which case tri and bc index its per-triangle data; a static cell has none.
bool first_hit(vec3 orig, vec3 dir, float tmin, float max_t, bool cutout, uint mask, out float t, out uint inst,
               out uint tri, out vec2 bc) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, u_tlas, gl_RayFlagsNoneEXT, mask, orig, tmin, dir, max_t);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        uint ci = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
        uint ct = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
        vec2 cb = rayQueryGetIntersectionBarycentricsEXT(rq, false);
        vec3 hit = orig + dir * rayQueryGetIntersectionTEXT(rq, false);
        if (keeps_hit(ci, ct, cb, hit, cutout, false)) rayQueryConfirmIntersectionEXT(rq);
    }
    t = 0.0; inst = 0u; tri = 0u; bc = vec2(0.0);
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) return false;
    t = rayQueryGetIntersectionTEXT(rq, true);
    inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
    tri = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
    bc = rayQueryGetIntersectionBarycentricsEXT(rq, true);
    return true;
}

// The stretch of a ray that lies inside the picture, t_in to t_out along dir; t_out <= t_in when none does. "Inside" is
// world_to_uv's test: within the four sides of the view and at least 0.2 m in front of the eye.
void view_span(vec3 orig, vec3 dir, out float t_in, out float t_out) {
    vec3 o = vec3(dot(RT_VROW0.xyz, orig), dot(RT_VROW1.xyz, orig), dot(RT_VROW2.xyz, orig));
    vec3 d = vec3(dot(RT_VROW0.xyz, dir), dot(RT_VROW1.xyz, dir), dot(RT_VROW2.xyz, dir));
    // Five planes, each negative on the inside, as value at the origin (a) and change per metre along the ray (b)
    float a[5] = float[5](RT_PX * o.x + o.z, -RT_PX * o.x + o.z, RT_PY * o.y + o.z,
                          -RT_PY * o.y + o.z, o.z + 0.2);
    float b[5] = float[5](RT_PX * d.x + d.z, -RT_PX * d.x + d.z, RT_PY * d.y + d.z,
                          -RT_PY * d.y + d.z, d.z);
    t_in = -1e30;
    t_out = 1e30;
    for (int i = 0; i < 5; i++) {
        if (abs(b[i]) < 1e-9) {
            if (a[i] > 0.0) t_out = -1e30;   // parallel to this plane and outside it: never in view
            continue;
        }
        float t = -a[i] / b[i];
        if (b[i] > 0.0) t_out = min(t_out, t);
        else t_in = max(t_in, t);
    }
}

// Does the ray meet a static cell between t0 and t1? Every triangle counts: the caller has picked a stretch outside
// the picture.
bool cells_hit(vec3 orig, vec3 dir, float t0, float t1) {
    if (t1 <= t0) return false;
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, u_tlas, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT, MASK_CELLS, orig, t0, dir, t1);
    while (rayQueryProceedEXT(rq)) {}
    return rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// Sun visibility for one ray, with or without the alpha cutout. Any hit settles it, so each query stops at the first
// one that counts: first the live frame, then the static cells on the stretches of the ray outside the picture.
float sun_ray(vec3 orig, vec3 dir, float tmin, float max_t, bool cutout, bool collect) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, u_tlas, gl_RayFlagsTerminateOnFirstHitEXT, MASK_LIVE, orig, tmin, dir, max_t);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        if (collect) atomicAdd(u_stats.candidates, 1u);
        uint tri = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
        vec2 bc = rayQueryGetIntersectionBarycentricsEXT(rq, false);
        if (alpha_keeps(tri, bc, cutout, collect)) rayQueryConfirmIntersectionEXT(rq);
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) return 0.0;
    if (!RT_HAS_CELLS) return 1.0;
    float t_in, t_out;
    view_span(orig, dir, t_in, t_out);
    if (t_out <= t_in || t_in >= max_t || t_out <= tmin) return cells_hit(orig, dir, tmin, max_t) ? 0.0 : 1.0;
    if (cells_hit(orig, dir, tmin, t_in)) return 0.0;
    return cells_hit(orig, dir, max(t_out, tmin), max_t) ? 0.0 : 1.0;
}

// Phase 10D: cosine-weighted direction around n, the sampling rule a diffuse bounce needs.
vec3 cosine_dir(vec3 n, float u1, float u2) {
    float r = sqrt(u1);
    float phi = 2.0 * PI * u2;
    vec3 t, b;
    build_basis(n, t, b);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(1.0 - u1, 0.0)));
}

// The compactor packs a face normal into two 0..1 components; this is the inverse, matching its formulas exactly.
vec3 oct_decode(vec2 e) {
    vec2 f = e * 2.0 - 1.0;
    vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * sign(n.xy + vec2(1e-6));
    return normalize(n);
}
