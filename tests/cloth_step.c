// Standalone. No game files or GPU required.
#include "../runtime/cloth_step.h"
#include <assert.h>

// Two pins and two free points, one beside each pin. `sway` moves the second pin only.
static float kick_run(float loose, float speed, float sway, int steps, float jump, float (*prev)[4]) {
    static ClothKick k;
    const uint16_t pin[2] = {0, 2};
    const float dt = 1.f / 30.f;
    float now[4][4] = {{0,1,0,7}, {0,.5f,0,7}, {1,1,0,7}, {1,.5f,0,7}}, before[4][4];
    memset(&k, 0, sizeof k);
    for (int s = 0; s < steps; s++) {
        for (int i = 0; i < 4; i++) now[i][0] += speed*dt * (float)(s > 4) + (i > 1 ? sway*dt * (float)(s > 4) : 0.f) + (s == 8 ? jump : 0.f);
        memcpy(prev, now, sizeof now);
        memcpy(before, now, sizeof now);
        cloth_kick(&k, (const float (*)[4])now, prev, 4, pin, 2, dt, dt, loose);
        assert(!memcmp(prev[0], before[0], 16) && !memcmp(prev[2], before[2], 16) && prev[1][3] == 7.f);
    }
    return (prev[1][0] - now[1][0]) / dt;   // the speed taken from the first free point in the last step
}

static void kick(void) {
    float p[4][4];
    assert(kick_run(1.f, 0.f, 0.f, 12, 0.f, p) == 0.f);         // standing still
    assert(fabsf(kick_run(1.f, 2.f, 0.f, 12, 0.f, p)) < 1.e-3f);   // steady running
    float half = kick_run(.5f, 1.f, 0.f, 6, 0.f, p), full = kick_run(1.f, 1.f, 0.f, 6, 0.f, p);
    assert(half > .2f && full > half && full < CLOTH_KICK);      // setting off: against the movement
    float dash = kick_run(1.f, 20.f, 0.f, 6, 0.f, p);
    assert(dash > full && dash < CLOTH_KICK_LIMIT);              // capped
    float far = kick_run(1.f, 0.f, 1.f, 6, 0.f, p);              // one side turns: its own point moves most
    assert((p[3][0] - (1.f + 1.f/30.f)) * 30.f > 2.f * far && far >= 0.f);
    for (int s = 9; s < 12; s++) assert(kick_run(1.f, 0.f, 0.f, s, 50.f, p) == 0.f);   // a teleport
    assert(kick_run(0.f, 1.f, 0.f, 6, 0.f, p) == 0.f);
}

int main(void) {
    for (int hz = 30; hz <= 240; hz += 30) {
        float dt = 1.f / hz;
        float ratio = cloth_step_ratio(dt * 30.f, dt);
        assert(fabsf(ratio * ratio * hz * hz - 900.f) < .001f);
    }
    assert(cloth_step_ratio(.25f, 1.f / 60.f) == .5f);
    assert(cloth_step_ratio(1.f, 1.f / 120.f) == 1.f);
    assert(cloth_step_ratio(2.f, 1.f / 15.f) == 1.f);
    assert(!cloth_step_ratio(0.f, 1.f / 60.f));
    assert(!cloth_step_ratio(.5f, NAN));
    assert(cloth_panel("SimulationMesh_Mant") == GARMENT_CAPE);
    assert(cloth_panel("Hood_001_Havok") == GARMENT_PANEL);
    assert(cloth_panel("Tunic_001_Havok") == GARMENT_PANEL);
    assert(!cloth_panel("SimulationMesh_Hair"));
    assert(!cloth_panel("SimulationMesh_Arm_Stone_A"));
    assert(!cloth_panel("Mantis"));
    // loose cloth: the panels above and ZGW's own, never hair, the body or jewelry
    assert(cloth_loose_panel("Mant_001_Havok") && cloth_loose_panel("SimulationMesh_Cape_ZGW"));
    assert(cloth_loose_panel("SimulationMesh_Shawl_ZGW") && cloth_loose_panel("SimulationMesh_ScarfB_ZGW"));
    assert(!cloth_loose_panel("SimulationMesh_BreastL_ZGW") && !cloth_loose_panel("SimulationMesh_HairSide_ZGW"));
    assert(!cloth_loose_panel("SimulationMesh_ShawlPin_ZGW") && !cloth_loose_panel("SimulationMesh_Belt_ZGW"));
    // 0 % leaves every value exactly as it was, more is always looser and nothing turns negative or gains speed
    for (unsigned type = 0; type < 20; type++) assert(cloth_loose_link(type, 0.f) == 1.f);
    for (int i = 1; i <= 100; i++) {
        float now = i / 100.f, was = (i-1) / 100.f;
        assert(cloth_loose_link(3, now) < cloth_loose_link(3, was) && cloth_loose_link(3, now) > 0.f);
        assert(cloth_loose_link(3, now) <= cloth_loose_link(1, now) && cloth_loose_link(2, now) == 1.f);
    }
    kick();
    assert(cloth_step_link(1) && cloth_step_link(14));
    assert(!cloth_step_link(2) && !cloth_step_link(5));
    return 0;
}
