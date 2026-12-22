// Standalone. No game files or GPU required: cc -O2 tests/cloth_fixed.c -lm
// A toy cloth with Havok's scheme (Verlet, a fixed number of constraint passes per call) hangs from pins that run,
// turn, stop and jump. Solved through cf_frame at any frame rate it has to stay close to the 30 fps cloth, much closer
// than the same solver called once per frame, and end in the same rest pose. A second cloth is held within 2 cm of a
// reference mesh, as ZGW's body meshes are: the solver has to get that mesh where the pins are, not at the frame.
#undef NDEBUG
#include "../runtime/cloth_fixed.h"
#include <assert.h>
#include <stdio.h>

enum { W = 5, H = 8, N = W*H, SECONDS = 24, MOVES = 60 };
typedef struct { unsigned i, j; float length, stiffness; } Link;
static Link links[4*N];
static unsigned link_count;
static uint16_t pin[W];
typedef struct { CfVec *now, *prev; float dt; int solves; } Cloth;
static int held;

static CfVec pin_at(double t, int i) {
    double run = t < 1 ? 0 : t < 2 ? .5 - .5*cos((t-1)*M_PI) : t < 3 ? 1 : t < 3.4 ? .5 + .5*cos((t-3)/.4*M_PI) : 0;
    double x = 0;
    for (int k = 0; k < 64; k++) {   // distance: the integral of the speed
        double u = t*(k+.5)/64;
        x += 5*(u < 1 ? 0 : u < 2 ? .5 - .5*cos((u-1)*M_PI) : u < 3 ? 1 : u < 3.4 ? .5 + .5*cos((u-3)/.4*M_PI) : 0)*t/64;
    }
    double turn = t < 3.6 ? 0 : t < 4.1 ? .8 - .8*cos((t-3.6)/.5*M_PI) : 1.6;
    double yaw = turn + run*.12*sin(t*2*M_PI*2.5);
    double y = 1.4 + run*.03*sin(t*2*M_PI*5) + (t > 4.5 && t < 5.1 ? 3*(t-4.5) - 5*(t-4.5)*(t-4.5) : 0);
    double px = (i-(W-1)/2.)*.1, pz = .02*(i&1);
    return (CfVec){(float)(x + px*cos(yaw) + pz*sin(yaw)), (float)y, (float)(pz*cos(yaw) - px*sin(yaw)), 1};
}

static void toy_solve(void *context, const CfVec *track) {
    Cloth *c = context;
    float dt = c->dt, keep = powf(.4f, dt);
    c->solves++;
    for (int i = W; i < N; i++) {
        CfVec old = c->now[i], v = (old - c->prev[i])*keep;
        v[1] -= 9.8f*dt*dt;
        c->prev[i] = old;
        c->now[i] = old + v;
    }
    for (int pass = 0; pass < 4; pass++) for (unsigned e = 0; e < link_count; e++) {
        Link l = links[e];
        CfVec d = c->now[l.j] - c->now[l.i];
        float q = sqrtf(cf_dot(d,d)), wi = l.i >= W;
        d *= (1.f - l.length/q)*l.stiffness/(wi + 1.f);
        d[3] = 0.f;
        c->now[l.i] += d*wi;
        c->now[l.j] -= d;
    }
    if (held) for (int i = W; i < N; i++) {
        CfVec d = c->now[i] - track[i];
        d[3] = 0.f;
        float q = sqrtf(cf_dot(d,d));
        if (q > .02f) c->now[i] -= d*(1.f - .02f/q);
    }
}

// The middle of the hem relative to the pins, sampled MOVES times a second.
static int run(int hz, int fixed, double out[SECONDS*MOVES][3]) {
    CfVec now[N], prev[N], last = {0};
    ClothFixed state = {0};
    Cloth c = {now, prev, 0, 0};
    int next = 0;
    for (int i = 0; i < N; i++) {
        now[i] = prev[i] = pin_at(0, i%W);
        now[i][1] = prev[i][1] = now[i][1] - .1f*(float)(i/W);
    }
    for (int f = 1; next < SECONDS*MOVES; f++) {
        float dt = 1.f/(float)hz;
        for (int i = 0; i < W; i++) now[i] = pin_at((double)f/hz, i);
        CfVec mesh[N];
        for (int i = 0; i < N; i++) {
            mesh[i] = pin_at((double)f/hz, i%W);
            mesh[i][1] -= .1f*(float)(i/W);
        }
        c.dt = CF_STEP;
        if (!fixed || !cf_frame(&state, now, prev, N, pin, W, mesh, N, dt, dt, toy_solve, &c)) {
            c.dt = dt;
            toy_solve(&c, mesh);
            for (int i = 0; i < W; i++) prev[i] = now[i];
        } else for (int i = 0; i < W; i++) {   // the pins are drawn where the body is
            CfVec d = now[i] - pin_at((double)f/hz, i);
            assert(cf_dot(d,d) == 0.f);
        }
        CfVec hem = {0};
        for (int i = 0; i < W; i++) hem += (now[N-1-i] - now[i])/(float)W;
        for (; next < SECONDS*MOVES && (double)next/MOVES <= (double)f/hz + 1e-9; next++) {
            float t = 1.f - (float)(((double)f/hz - (double)next/MOVES)*hz);
            for (int a = 0; a < 3; a++) out[next][a] = f == 1 ? hem[a] : last[a] + (hem[a]-last[a])*t;
        }
        last = hem;
    }
    cf_free(&state);
    return c.solves;
}

static double apart(double a[][3], double b[][3], int from, int to) {
    double sum = 0;
    for (int i = from; i < to; i++) for (int k = 0; k < 3; k++) sum += (a[i][k]-b[i][k])*(a[i][k]-b[i][k]);
    return sqrt(sum/(to-from));
}

static void check_fit(void) {
    CfVec from[4] = {{1,2,3,1}, {1.2f,2,3,1}, {1,2.3f,3.1f,1}, {1.1f,2,3.3f,1}}, to[4];
    float c = cosf(.3f), s = sinf(.3f);
    for (int i = 0; i < 4; i++)
        to[i] = (CfVec){c*from[i][0] + s*from[i][2] + 5, from[i][1] - 1, c*from[i][2] - s*from[i][0], 1};
    CfMove m = cf_fit(from, to, 4);
    for (int i = 0; i < 4; i++) {
        CfVec d = cf_carry(&m, from[i]) - to[i];
        assert(sqrtf(cf_dot(d,d)) < .01f);
    }
    m = cf_fit(from, to, 1);   // one pin: moved, not turned
    CfVec d = cf_carry(&m, from[1]) - (to[0] + from[1] - from[0]);
    assert(cf_dot(d,d) < 1.e-10f);
}

int main(void) {
    static double base[SECONDS*MOVES][3], native[SECONDS*MOVES][3], fixed[SECONDS*MOVES][3];
    static const int rates[] = {34, 40, 48, 50, 60, 72, 75, 90, 100, 120, 144, 165, 200, 240};
    check_fit();
    for (int i = 0; i < W; i++) pin[i] = (uint16_t)i;
    for (int kind = 0; kind < 3; kind++) {
        int soft = kind == 1;
        float k = kind ? .3f : 1.f;
        held = kind == 2;
        link_count = 0;
        for (unsigned y = 0; y < H; y++) for (unsigned x = 0; x < W; x++) {
            unsigned i = y*W + x;
            if (x+1 < W && y) links[link_count++] = (Link){i, i+1, .1f, k};
            if (y+1 < H) links[link_count++] = (Link){i, i+W, .1f, k};
            if (y+1 < H && x+1 < W) {
                links[link_count++] = (Link){i, i+W+1, .1414f, k*.5f};
                links[link_count++] = (Link){i+1, i+W, .1414f, k*.5f};
            }
        }
        run(30, 0, base);
        assert(run(30, 1, fixed) == run(30, 0, base) && apart(base, fixed, 0, SECONDS*MOVES) == 0);
        for (size_t r = 0; r < sizeof rates/sizeof *rates; r++) {
            run(rates[r], 0, native);
            int solves = run(rates[r], 1, fixed);
            double was = apart(base, native, MOVES/2, 7*MOVES), is = apart(base, fixed, MOVES/2, 7*MOVES);
            double rest = apart(base, fixed, (SECONDS-1)*MOVES, SECONDS*MOVES);
            printf("%s %3d fps: %6.1f mm from 30 fps per frame, %5.1f mm fixed, %4.1f mm at rest, %d solves\n",
                   held ? "held " : soft ? "soft " : "stiff", rates[r], was*1e3, is*1e3, rest*1e3, solves);
            assert(is < (held ? .01 : .06) && rest < .015);
            if (rates[r] >= 60 && !held) assert(is < .5*was);
            assert(solves <= SECONDS*30 + 2);
        }
    }
    return 0;
}
