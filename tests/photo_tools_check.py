"""The photo tools without the game: python tests/photo_tools_check.py [--cc clang]

- tests/photo_tools_check.c: the free camera's arithmetic, the screenshot crop, self-timer and HUD steps.
- The colour ranges, split toning and fade of runtime/shaders/scene_grade.comp: the shader's own functions are compiled
  as C++ (Clang's vector types take GLSL's swizzles) and run over the whole colour cube. Neutral settings must return
  every colour unchanged, greys must stay grey, a turned colour must keep its lightness and stay displayable, and
  neighbouring colours must stay neighbours, so no edge shows where two ranges meet.
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHIM = r'''
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
typedef float vec2 __attribute__((ext_vector_type(2)));
typedef float vec3 __attribute__((ext_vector_type(3)));
typedef float vec4 __attribute__((ext_vector_type(4)));
typedef int ivec4 __attribute__((ext_vector_type(4)));
static vec2 mk2(float a, float b) { return vec2{a, b}; }
static vec3 mk3(float a) { return vec3{a, a, a}; }
static vec3 mk3(float a, float b, float c) { return vec3{a, b, c}; }
static vec3 mk3(float a, vec2 b) { return vec3{a, b.x, b.y}; }
static float dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float length(vec2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
static float length(vec3 a) { return std::sqrt(dot(a, a)); }
static float sign(float x) { return (float)((x > 0) - (x < 0)); }
static float clamp(float x, float a, float b) { return std::min(std::max(x, a), b); }
static vec3 clamp(vec3 v, float a, float b) { return mk3(clamp(v.x, a, b), clamp(v.y, a, b), clamp(v.z, a, b)); }
static float mix(float a, float b, float t) { return a * (1 - t) + b * t; }
static float smoothstep(float a, float b, float x) { float t = clamp((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
static float degrees(float r) { return r * 57.29577951f; }
static float atan(float y, float x) { return std::atan2(y, x); }
static bool ge(vec3 a, vec3 b) { return a.x >= b.x && a.y >= b.y && a.z >= b.z; }
static bool le(vec3 a, vec3 b) { return ge(b, a); }
using std::max; using std::pow; using std::abs; using std::exp; using std::sin; using std::cos;
static const vec3 REC709 = {0.2126f, 0.7152f, 0.0722f};
static struct { ivec4 size_flags; vec4 extra, split_sh, split_hi, band_sat, band_hue, band_rest; } u;
'''
MAIN = r'''
#define CHECK(ok) do { if (!(ok)) { printf("failed: %s (line %d; colour %g %g %g)\n", #ok, __LINE__, c.x, c.y, c.z); exit(1); } } while (0)
enum { N = 32 };
static float dec(float v) { return v <= 0.04045f ? v / 12.92f : pow((v + 0.055f) / 1.055f, 2.4f); }
static float enc(float v) { v = clamp(v, 0, 1); return v <= 0.0031308f ? v * 12.92f : 1.055f * pow(v, 1 / 2.4f) - 0.055f; }
static vec3 dec3(vec3 c) { return mk3(dec(c.x), dec(c.y), dec(c.z)); }
static vec3 enc3(vec3 c) { return mk3(enc(c.x), enc(c.y), enc(c.z)); }
static float far(vec3 a, vec3 b) { return max(max(abs(a.x - b.x), abs(a.y - b.y)), abs(a.z - b.z)); }
static vec3 cube(int r, int g, int b) { return mk3(r / (float)N, g / (float)N, b / (float)N); }
static void bands(float sat, float hue) {
    u.band_sat = vec4{sat, sat, sat, sat}, u.band_hue = vec4{hue, hue, hue, hue}, u.band_rest = vec4{sat, sat, hue, hue};
}
int main() {
    vec3 c = mk3(0);
    const float q = 0.785398f;
    float worst = 0;
    for (int job = 0; job < 7; job++) {
        bands(1, 0);
        if (job == 1) bands(0, 0);
        if (job == 2) bands(2, 0);
        if (job == 3) bands(1, q);
        if (job == 4) bands(1, -q);
        if (job == 5) u.band_sat = vec4{0, 2, 0, 2}, u.band_rest = vec4{0, 2, 0, 0};             // neighbours far apart
        if (job == 6) u.band_hue = vec4{q, -q, q, -q}, u.band_rest = vec4{1, 1, q, -q};
        for (int r = 0; r <= N; r++) for (int g = 0; g <= N; g++) for (int b = 0; b <= N; b++) {
            c = cube(r, g, b);
            vec3 lin = dec3(c), out = oklab_ranges(lin);
            CHECK(std::isfinite(out.x + out.y + out.z));
            if (job == 0) CHECK(far(enc3(out), c) < 0.002f);
            if (r == g && g == b) CHECK(far(enc3(out), c) < 0.004f);
            if (job == 1) { vec3 e = enc3(out); CHECK(max(abs(e.x - e.y), abs(e.y - e.z)) < 0.004f); }
            CHECK(abs(lin_to_oklab(out).x - lin_to_oklab(lin).x) < 0.004f);
            CHECK(ge(out, mk3(-0.004f)) && le(out, mk3(1.004f)));
        }
        // along each side of the cube's hue circle, in 8-bit steps: no jump in the result
        for (int edge = 0; edge < 6; edge++) for (int lo = 0; lo <= 200; lo += 40) {
            vec3 last = mk3(0);
            for (int i = lo; i <= 255; i++) {
                float hi = 1, low = lo / 255.f, up = i / 255.f, dn = (255 + lo - i) / 255.f;
                c = edge == 0 ? mk3(hi, up, low) : edge == 1 ? mk3(dn, hi, low) : edge == 2 ? mk3(low, hi, up)
                  : edge == 3 ? mk3(low, dn, hi) : edge == 4 ? mk3(up, low, hi) : mk3(hi, low, dn);
                vec3 out = lin_to_oklab(clamp(oklab_ranges(dec3(c)), 0, 1));
                if (i > lo) worst = max(worst, length(out - last));
                last = out;
            }
        }
    }
    printf("largest step between neighbouring 8-bit colours: %.3f in OkLab\n", worst);
    c = mk3(0); CHECK(worst < 0.03f);   // about one just noticeable difference, at settings that pull neighbours apart
    // the green range alone: pure green changes, pure red and blue do not
    bands(1, 0), u.band_sat.z = 0;
    c = mk3(0, 1, 0); CHECK(far(oklab_ranges(c), c) > 0.2f);
    c = mk3(1, 0, 0); CHECK(far(oklab_ranges(c), c) < 0.004f);
    c = mk3(0, 0, 1); CHECK(far(oklab_ranges(c), c) < 0.004f);

    const vec3 blue = {-0.0253f, -0.0253f, 0.3247f}, red = {0.2756f, -0.0744f, -0.0744f};
    for (int job = 0; job < 4; job++) {
        u.size_flags.z = job ? 128 : 0;
        u.extra.w = job == 3 ? 1 : 0;
        for (int k = 0; k < 3; k++) u.split_sh[k] = job ? blue[k] : 0, u.split_hi[k] = job ? red[k] : 0;
        u.split_sh.w = job == 2 ? 2 : 1;
        for (int r = 0; r <= N; r++) for (int g = 0; g <= N; g++) for (int b = 0; b <= N; b++) {
            c = cube(r, g, b);
            vec3 out = split_tone(c);
            if (!job) CHECK(far(out, c) < 1e-6f);
            if (job && job < 3) CHECK(abs(dot(out, REC709) - dot(c, REC709)) < 0.002f);   // tints keep the brightness
        }
    }
    u.extra.w = 0;
    c = mk3(0); CHECK(far(split_tone(c), c) < 1e-6f);                       // black stays black under the tint
    c = mk3(0.2f); { vec3 o = split_tone(c); CHECK(o.z > o.x + 0.05f); }    // dark grey turns blue
    c = mk3(0.9f); { vec3 o = split_tone(c); CHECK(o.x > o.z + 0.1f); }     // bright grey turns red
    u.size_flags.z = 0, u.extra.w = 1;
    c = mk3(0); CHECK(abs(split_tone(c).x - 0.12f) < 1e-5f);                // the fade alone
    c = mk3(1); CHECK(abs(split_tone(c).x - 0.94f) < 1e-5f);
    puts("grade functions: ok");
}
'''


def function(src, name):
    m = re.search(r'^\w+ ' + name + r'\(.*?^\}|^\w+ ' + name + r'\([^\n]*\}$', src, re.S | re.M)
    line = re.search(r'^\w+ ' + name + r'\([^\n]*\}$', src, re.M)
    return line.group(0) if line else m.group(0)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default='clang')
    cc = ap.parse_args().cc
    src = (ROOT / 'runtime/shaders/scene_grade.comp').read_text(encoding='utf-8')
    glsl = '\n'.join(function(src, f) for f in ('oklab_cbrt', 'lin_to_oklab', 'oklab_to_lin', 'oklab_in_gamut', 'oklab_chroma',
                                                'oklab_ranges', 'split_tone'))
    glsl = glsl.replace('all(greaterThanEqual(', '(ge(').replace('all(lessThanEqual(', '(le(')
    glsl = re.sub(r'float\[7\]\(([^;]*)\);', r'{\1};', glsl)
    glsl = re.sub(r'\bvec([23])\(', r'mk\1(', glsl)
    glsl = re.sub(r'(\d\.\d+|\de-?\d+)\b(?!f)', r'\1f', glsl)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'grade.cpp').write_text(SHIM + glsl + MAIN, encoding='utf-8')
        subprocess.run([cc, '-O2', '-x', 'c++', '-std=c++17', '-w', str(tmp / 'grade.cpp'), '-o', str(tmp / 'grade.exe'), '-lm'],
                       check=True)
        # ui/menu.h names some Vulkan types in functions this check never calls: no SDK needed for that
        (tmp / 'vulkan').mkdir()
        (tmp / 'vulkan/vulkan.h').write_text('typedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue, *VkCommandBuffer;\n'
                                             'typedef int VkFormat;\n')
        subprocess.run([cc, '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Wno-missing-field-initializers', '-I', str(tmp), '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests/photo_tools_check.c'), '-o', str(tmp / 'tools.exe'), '-lm'], check=True)
        subprocess.run([str(tmp / 'tools.exe')], check=True)
        subprocess.run([str(tmp / 'grade.exe')], check=True)


if __name__ == '__main__':
    main()
