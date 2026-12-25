#version 450
#extension GL_GOOGLE_include_directive : require
// World particles, the motion vectors the upscalers and frame generation follow them by: written over the scene's own
// where a particle covers enough of the pixel to be what shows there.
#include "particles.glsl"
#include "particles_shape.glsl"
layout(location = 0) out vec2 o_mv;

void main() {
    float shade, a = shape(shade) * i_light.a;
    if (a < 0.2) discard;
    if (a * seen() < 0.2) discard;
    o_mv = i_mv;
}
