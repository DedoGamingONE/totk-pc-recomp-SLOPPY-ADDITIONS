// The lines about a player (coop_pose.c) and their motion as shown (coop_track.c). No game, no connection.
// clang -std=gnu2x -Iruntime tests/coop_pose_test.c runtime/coop_pose.c runtime/coop_track.c
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "coop_math.h"
#include "coop_track.h"

static float rnd(float a, float b) { return a + (b - a) * (float)rand() / (float)RAND_MAX; }
static void turn(float q[4]) { for (int i = 0; i < 4; i++) q[i] = rnd(-1, 1); quat_unit(q); }
static float between(const float a[4], const float b[4]) {   // degrees
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return 2 * acosf(fminf(d, 1)) * 57.29578f;
}
static void bone(PoseBone *b) {
    float q[4];
    turn(q);
    for (int i = 0; i < 4; i++) b->q[i] = (int16_t)lrintf(q[i] * 32767);
    for (int i = 0; i < 3; i++) b->t[i] = (int16_t)rnd(-2000, 2000);
}
static float apart(const PoseBone *a, const PoseBone *b) {
    float x[4], y[4];
    for (int i = 0; i < 4; i++) x[i] = a->q[i], y[i] = b->q[i];
    quat_unit(x), quat_unit(y);
    return between(x, y);
}
static void part(Pose *p, int k, int n) {
    p->part[k].state = PART_HERE, p->part[k].bones = n;
    for (int i = 0; i < 3; i++) p->part[k].pos[i] = rnd(-4000, 4000);
    turn(p->part[k].rot);
    for (int i = 0; i < n; i++) bone(&p->bone[pose_first(k) + i]);
}

int main(void) {
    for (int i = 0; i < 20000; i++) {   // matrix and back, also the halves turned over
        float q[4], m[9], r[4];
        turn(q);
        if (i % 4 == 0) q[i / 4 % 4] = 0, quat_unit(q);
        quat_to_matrix(q, m);
        assert(quat_from_matrix(m, r) && between(q, r) < 0.1f);
        uint8_t entry[0x60] = {0};
        float place[3] = {rnd(-3, 3), rnd(-3, 3), 90};
        for (int c = 0; c < 9; c++) memcpy(entry + 0x20 + 0x10 * (c % 3) + 4 * (c / 3), &m[c], 4);
        memcpy(entry + 0x50, place, 12);
        PoseBone b;
        float out[7];
        pose_bone_pack(entry, &b), pose_bone_mix(&b, &b, 0.5f, out);
        assert(between(q, out) < 0.1f && fabsf(out[4] - place[0]) < 0.0006f && fabsf(out[6] - 32.767f) < 0.001f);
    }

    static Pose p, r;
    static PoseSent sent;
    static PoseHeard heard;
    static char line[POSE_TEXT], copy[POSE_TEXT];
    p = (Pose){.t = 1234567890123, .pos = {-1234.5f, 88.25f, 4000.125f}, .frame = 12.5f, .stamina = 2000, .rescue = 1, .down = 0xdeadbeef, .approval = {1, 0, 3, 0xffffffff},
               .vitals = {13, 40, 1}, .teleport = 1, .net = {1, 0, 45, 3, 2, 0}, .fps = 60, .wait_kb = 3, .pass_ms = 7, .menu = 1, .level = POSE_LEVEL,
               .gear = {1, 1, 2, 0, 1, {1, 0}, 0.75f, {2500, 8000}}, .horse = {"GameRomHorse00L", {"Mane_1", "", "Saddle_1"}, 3, 2, 1, 1, 1, {1, 2, 3}, 2},
               .hung = "Weapon_L", .hang = {0.5f, -1}};
    snprintf(p.anim, sizeof p.anim, "Climb_Wall_Move_U"), turn(p.rot);
    part(&p, POSE_LINK, LINK_BONES), part(&p, POSE_HORSE, HORSE_BONES), part(&p, POSE_GLIDER, 17);
    size_t n = pose_write(line, sizeof line, 0, &p, &sent, 0, 1000), whole = n;
    assert(n && line[n - 1] == '\n' && strlen(line) == n && !pose_write(copy, 3000, 0, &p, &sent, 0, 1000));
    line[n - 1] = 0;
    assert(pose_read(line, &r, &heard));
    assert(r.t == p.t && r.pos[0] == p.pos[0] && r.pos[2] == p.pos[2] && between(r.rot, p.rot) < 0.1f && !strcmp(r.anim, p.anim) && r.frame == 12.5f);
    assert(r.stamina == 2000 && r.rescue && r.down == p.down && !memcmp(r.approval, p.approval, sizeof p.approval) && !memcmp(&r.vitals, &p.vitals, sizeof r.vitals));
    assert(r.teleport && !memcmp(&r.net, &p.net, sizeof r.net) && r.fps == 60 && r.wait_kb == 3 && r.pass_ms == 7 && r.menu && r.level == POSE_LEVEL);
    assert(!memcmp(&r.gear, &p.gear, sizeof r.gear) && !memcmp(&r.horse, &p.horse, sizeof r.horse) && !strcmp(r.hung, p.hung) && !memcmp(r.hang, p.hang, sizeof r.hang));
    for (int k = 0; k < POSE_PARTS; k++) {
        assert(r.part[k].state == PART_HERE && r.part[k].bones == p.part[k].bones);
        assert(!memcmp(&r.bone[pose_first(k)], &p.bone[pose_first(k)], (size_t)p.part[k].bones * sizeof(PoseBone)));
        if (k) assert(fabsf(r.part[k].pos[1] - p.part[k].pos[1]) < 0.001f && between(r.part[k].rot, p.part[k].rot) < 0.1f);
    }

    // packed: from the last whole bones, small, and close to what was meant even when one of the lines never came
    memset(&heard, 0, sizeof heard), memset(&sent, 0, sizeof sent);
    float worst = 0;
    size_t most = 0;
    int wholes = 0, got = 0;
    for (int i = 0; i < 600; i++) {
        for (int k = 0; k < 40; k++) bone(&p.bone[3 * k % LINK_BONES]);
        p.t++;
        n = pose_write(line, sizeof line, 2, &p, &sent, 1, 1000 + 33u * (unsigned)i);
        int full = n > whole - 100;
        wholes += full;
        if (!full && n > most) most = n;
        if (!full && i % 3 == 0) continue;
        line[n - 1] = 0;
        assert(pose_read(line, &r, &heard) && r.part[POSE_LINK].state == PART_HERE && r.part[POSE_HORSE].state == PART_HERE && r.part[POSE_GLIDER].bones == 17), got++;
        for (int k = 0; k < POSE_BONES; k++) {
            if (k >= pose_first(POSE_GLIDER) + 17) break;
            float a = apart(&r.bone[k], &p.bone[k]);
            worst = a > worst ? a : worst;
            assert(!memcmp(r.bone[k].t, p.bone[k].t, 6));
        }
    }
    printf("packed: at most %zu bytes of %zu, %d whole of 600, worst turn off by %.3f degrees\n", most, whole, wholes, worst);
    assert(worst < 0.08f && wholes >= 9 && wholes <= 12 && most < whole / 2 && got > 400);
    memset(&heard, 0, sizeof heard);   // someone who just came: no bones until whole ones do, everything else at once
    n = pose_write(line, sizeof line, 2, &p, &sent, 1, 1000 + 33 * 600);
    line[n - 1] = 0;
    assert(pose_read(line, &r, &heard) && r.part[POSE_LINK].state == PART_NONE && r.t == p.t);

    // looks
    CoopLooks l = {.name = "A\tB", .worn = {"Armor_1044_Head", "", "Armor_2_Lower"}, .equip = "Weapon_Sword_1+Item|Shield|Bow", .character = "zelda", .dye = {1, 15, 0},
                   .has_zgw = 1, .zgw = {17, 21, 20, 1, 2, 3, 4, 5, 6, 7}, .options = 0x5a, .has_color = 1, .color = 0x12ab9f, .has_patches = 1, .patches = 0x0badf00d, .team = 3}, m;
    l.name[1] = ' ';
    n = looks_write(line, sizeof line, 3, &l), line[n - 1] = 0;
    assert(looks_read(line, &m) && !memcmp(&l, &m, sizeof l));
    n = looks_write(line, sizeof line, 3, &l), strcpy(line + n - 1, "\tnews\tmore");   // a later version says more
    assert(looks_read(line, &m) && !memcmp(&l, &m, sizeof l));
    n = looks_write(line, sizeof line, 3, &l), line[n - 2] = '5', line[n - 1] = 0;
    assert(looks_read(line, &m) && !m.team);
    l.zgw[2] = 22;   // out of range: not said
    n = looks_write(line, sizeof line, 3, &l), line[n - 1] = 0;
    assert(looks_read(line, &m) && !m.has_zgw);
    char first[] = "W\t1\tOld\ta\tb\tc";   // the first version's
    assert(looks_read(first, &m) && !strcmp(m.name, "Old") && !strcmp(m.worn[2], "c") && !m.has_color && !m.has_patches && !*m.equip);
    assert(pose_character_known("zelda") && !pose_character_known("") && !pose_character_known("zeld") && !pose_character_known("|") && !pose_character_known(NULL));

    // anything may come from another game: no crash, nothing that is not a number
    char base[2][POSE_TEXT];
    pose_write(base[0], POSE_TEXT, 0, &p, &sent, 0, 90000), pose_write(base[1], POSE_TEXT, 1, &p, &sent, 1, 90001);
    static const char junk[] = "\t\t,,;:*~-.019azAZ+/=nfe\x7f\xff";
    int taken = 0;
    for (int i = 0; i < 60000; i++) {
        strcpy(copy, base[i & 1]);
        size_t len = strlen(copy);
        for (int k = rand() % 6; k >= 0; k--) copy[2 + (rand() % 3 ? rand() % 300 : rand() % (int)(len - 2))] = junk[rand() % (int)(sizeof junk - 1)];
        if (i % 5 == 0) copy[rand() % (int)len] = 0;
        if (!pose_read(copy, &r, &heard)) continue;
        taken++;
        assert(isfinite(r.pos[0] + r.pos[1] + r.pos[2] + r.rot[0] + r.rot[3] + r.gear.charge) && !memchr(r.anim, 0x7f, strlen(r.anim)));
        for (int k = 1; k < POSE_PARTS; k++) assert(r.part[k].bones <= pose_most(k) && isfinite(r.part[k].pos[0] + r.part[k].rot[2]));
    }
    assert(taken > 1000);

    // motion: 8 m/s, a pose every 16 ms that takes 20 to 45 ms to come; shown at 60 a second the steps stay even
    static Track t;
    double arrive[2000];
    for (int i = 0; i < 2000; i++) arrive[i] = 5000 + i * 16 + rnd(20, 45), arrive[i] = i && arrive[i] < arrive[i - 1] ? arrive[i - 1] : arrive[i];
    int next = 0;
    float last = 0, low = 99, high = 0;
    TrackView v;
    for (double now = 5000; now < 36000; now += 1000 / 60.0) {
        for (; next < 2000 && arrive[next] <= now; next++) p.t = 777000 + next * 16, p.pos[0] = next * 0.128f, p.pos[1] = p.pos[2] = 0, track_add(&t, &p, arrive[next]);
        if (!track_view(&t, now, &v)) continue;
        float pos[3], rot[4];
        track_place(&v, pos, rot);
        if (now > 9000) low = fminf(low, pos[0] - last), high = fmaxf(high, pos[0] - last);
        last = pos[0];
    }
    printf("steps %.4f to %.4f m (even: 0.1333), %d ms behind\n", low, high, t.timing.delay);
    assert(low > 0.110f && high < 0.156f && t.timing.delay < 130);
    float stop = last, pos[3];
    assert(track_view(&t, 38000, &v)), track_place(&v, pos, NULL);   // no more poses: on for a moment, then still
    assert(pos[0] >= stop && pos[0] < 2000 * 0.128f + 8 * 0.21f);
    p.t += 16, p.pos[0] += 100, track_add(&t, &p, 38010);   // a jump: there at once
    assert(t.n == 1 && track_view(&t, 38011, &v)), track_place(&v, pos, NULL);
    assert(pos[0] == p.pos[0]);
    p.t = 5, track_add(&t, &p, 38050);   // their clock began again
    assert(t.n == 1 && track_newest(&t)->t == 5);
    puts("Pose lines, packed bones, looks, junk and motion passed");
}
