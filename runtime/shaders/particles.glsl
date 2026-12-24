// What the particle shaders share: the frame's uniform block and one draw's push constants (runtime/vk_particles.c
// PartUBO, PartPC), and the reading of the game's linear depth.
layout(binding = 0, std140) uniform Part {
    vec4 view[3];    // world to view rows, this frame (the rotation is used; positions are relative to the camera)
    vec4 pview[3];   // the same of the frame before
    vec4 proj;       // px, py, near (m), far (m)
    vec4 size;       // width, height, 1 / width, 1 / height of the scene
    vec4 jit;        // xy: this frame's jitter (pixels, window x right, y down), zw: px, py of the frame before
    vec4 dcam;       // xyz: the camera's move since the frame before (world, m), w: the clock's step (s)
    vec4 time;       // x: the clock (s, wraps at 1024), y: the ground height factor (sun's height, 0: no shadow maps),
                     // z: 1 with the interior mask bound, w: 1 with the environment cube bound
    vec4 sun;        // xyz: world direction toward the sun or moon, w: metres for a step of 1 in the maps' depth
    vec4 sunc;       // rgb: its light, w: unused
    vec4 player;     // xyz: Link's feet relative to the camera (m), w: 1 when known
    vec4 cam;        // xyz: the camera in the world (m), for the drips' stored places
    vec4 splits;     // xyz: view depths where cascades 1, 2, 3 begin
    vec4 m[16];      // four rows (x, y, depth, w) for each cascade: view space to the shadow map
} u;

layout(push_constant) uniform PC {
    vec4 box;        // xyz: the box around the camera the particles fill (m); x 0: an emitter, y its radius, z its height
    vec4 off;        // xyz: where the box's lattice lies relative to the camera (0..1) or the emitter relative to the
                     // camera (m), w: the kind (KIND_*)
    vec4 wind;       // xyz: the wind's move since the frame before (m), w: opacity 0..1
    vec4 par;        // x: size (m), y: brightness of its own light, z: 1 = stays out of interiors, w: seed
} pc;

const int KIND_FIREFLY = 0, KIND_BUTTERFLY = 1, KIND_LEAF = 2, KIND_ASH = 3, KIND_SNOW = 4, KIND_DRIP = 5,
          KIND_SPARKLE = 6;

// The view depth (m) of the game's linear depth: (depth - near) / (far - near), the sky at the far end
float lin_z(float d) {
    d = d <= 0.0 || d >= 0.999 ? 1.0 : d;
    return d * (u.proj.w - u.proj.z) + u.proj.z;
}
