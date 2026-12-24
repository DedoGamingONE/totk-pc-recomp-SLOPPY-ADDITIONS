// Rotations for the online co-op. A quaternion is x, y, z, w; a matrix is a row-major 3x3 whose columns are the turned axes, as
// the game keeps an actor's rotation.
#pragma once
#include <math.h>

static inline int quat_unit(float q[4]) {   // to length 1; 0 (and no rotation) when it has none
    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    int ok = l > 1e-6f && l < 1e6f;
    for (int i = 0; i < 4; i++) q[i] = ok ? q[i] / l : i == 3;
    return ok;
}

// From the component that is largest, so nothing is divided by a small number.
static inline int quat_from_matrix(const float m[9], float q[4]) {
    float trace = m[0] + m[4] + m[8];
    int i = m[4] > m[0];
    if (m[8] > m[4 * i]) i = 2;
    if (trace > m[4 * i]) {
        float s = 2 * sqrtf(1 + trace);
        q[3] = s / 4;
        for (int a = 0; a < 3; a++) {
            int b = (a + 1) % 3, c = (a + 2) % 3;
            q[a] = (m[3 * c + b] - m[3 * b + c]) / s;
        }
    } else {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        float s = 2 * sqrtf(1 + 2 * m[4 * i] - trace);
        q[i] = s / 4;
        q[j] = (m[3 * j + i] + m[3 * i + j]) / s;
        q[k] = (m[3 * k + i] + m[3 * i + k]) / s;
        q[3] = (m[3 * k + j] - m[3 * j + k]) / s;
    }
    return quat_unit(q);
}

static inline void quat_to_matrix(const float q[4], float m[9]) {
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        m[4 * i] = 1 - 2 * (q[j] * q[j] + q[k] * q[k]);
        m[3 * i + j] = 2 * (q[i] * q[j] - q[k] * q[3]);
        m[3 * j + i] = 2 * (q[i] * q[j] + q[k] * q[3]);
    }
}

// Between two rotations the short way round; the steps are small, so the straight line back on the sphere is close enough.
static inline void quat_mix(const float a[4], const float b[4], float u, float out[4]) {
    float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], ub = dot < 0 ? -u : u;
    for (int i = 0; i < 4; i++) out[i] = a[i] * (1 - u) + b[i] * ub;
    quat_unit(out);
}

static inline void quat_times(const float a[4], const float b[4], float out[4]) {   // first b, then a
    float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] + a[1] * b[3] + a[2] * b[0] - a[0] * b[2],
                  a[3] * b[2] + a[2] * b[3] + a[0] * b[1] - a[1] * b[0], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    for (int i = 0; i < 4; i++) out[i] = r[i];
}
static inline void quat_back(const float q[4], float out[4]) { for (int i = 0; i < 4; i++) out[i] = i < 3 ? -q[i] : q[i]; }
static inline void quat_turn(const float q[4], const float v[3], float out[3]) {
    float m[9], x = v[0], y = v[1], z = v[2];
    quat_to_matrix(q, m);
    for (int i = 0; i < 3; i++) out[i] = m[3 * i] * x + m[3 * i + 1] * y + m[3 * i + 2] * z;
}
