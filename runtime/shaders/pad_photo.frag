#version 450
// Stands in for the game's copy that shrinks the finished picture into a Purah Pad photo (runtime/vk_pad_photo.c): the
// game reads one bilinear sample per photo pixel, which at a 3840x2160 picture leaves out eight of nine pixels. This
// weighs every pixel under the photo pixel instead, with a Catmull-Rom filter as wide as the shrink. Binding 1 is
// combined handle 0x8, the game's fragment texture slot 0 (gfx_shader.c handle_slot); location 0 is the texture
// coordinate the game's vertex shader writes.
layout(binding = 1) uniform sampler2D u_src;
layout(location = 0) in vec4 v_uv;
layout(location = 0) out vec4 out_color;

float weight(float x) {
    x = abs(x);
    if (x < 1.0) return (1.5 * x - 2.5) * x * x + 1.0;
    if (x < 2.0) return ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0;
    return 0.0;
}

void main() {
    ivec2 size = textureSize(u_src, 0);
    vec2 pos = v_uv.xy * vec2(size) - 0.5;
    // picture pixels per photo pixel; never below 1, where the filter is plain Catmull-Rom scaling
    vec2 scale = clamp(vec2(length(vec2(dFdx(pos.x), dFdy(pos.x))), length(vec2(dFdx(pos.y), dFdy(pos.y)))), 1.0, 8.0);
    ivec2 lo = ivec2(ceil(pos - 2.0 * scale)), hi = ivec2(floor(pos + 2.0 * scale));
    vec3 sum = vec3(0.0), least = vec3(1.0), most = vec3(0.0);
    float total = 0.0;
    for (int y = lo.y; y <= hi.y; y++) {
        float wy = weight((float(y) - pos.y) / scale.y);
        for (int x = lo.x; x <= hi.x; x++) {
            float w = wy * weight((float(x) - pos.x) / scale.x);
            // The photo holds 0 to 1: a highlight above that counts as white, or its edge would stay a staircase.
            vec3 c = clamp(texelFetch(u_src, clamp(ivec2(x, y), ivec2(0), size - 1), 0).rgb, 0.0, 1.0);
            sum += c * w, total += w;
            // The pixels under the photo pixel itself bound the result: no dark or bright rims beside strong edges.
            if (abs(float(x) - pos.x) <= scale.x && abs(float(y) - pos.y) <= scale.y) least = min(least, c), most = max(most, c);
        }
    }
    out_color = vec4(clamp(sum / total, least, most), textureLod(u_src, v_uv.xy, 0.0).a);
}
