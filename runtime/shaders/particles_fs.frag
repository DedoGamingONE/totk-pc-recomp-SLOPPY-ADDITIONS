#version 450
#extension GL_GOOGLE_include_directive : require
// World particles, the picture: blended over the scene colour as colour + scene * (1 - alpha). Lights of their own
// (fireflies, embers, sparkles) add to it and hide nothing.
#include "particles.glsl"
#include "particles_shape.glsl"
layout(location = 0) out vec4 o_col;

void main() {
    float shade, a = shape(shade) * i_light.a;
    if (a < 0.002) discard;
    a *= seen();
    int kind = int(i_a.x);
    bool glows = kind == KIND_FIREFLY || kind == KIND_SPARKLE || i_a.x == float(KIND_ASH) + 0.5;
    if (kind == KIND_DRIP) a *= 0.55;
    o_col = vec4(i_light.rgb * shade * a, glows ? 0.0 : min(a, 1.0));
}
