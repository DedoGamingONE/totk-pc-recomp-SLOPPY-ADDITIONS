// The port's own displays over the game's screen: health over enemies (TOTK_ENEMY_HEALTH), damage a second
// (TOTK_DAMAGE_METER), Link's stamina (TOTK_STAMINA_BAR), the uses left on his gear (TOTK_DURABILITY_HUD) and the marker
// on the actor chosen in the actor watcher. They are drawn from what actors.c reads and change nothing in the game.
//
// They show only while the game draws its world with the HUD on: not on the map or a loading screen (no scene camera),
// and not while the HUD is hidden for the free camera or a photo. A place in the world is brought to the screen with the
// scene's own camera; there is no test against the scenery, so a label also shows through a wall.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <unordered_map>

#include "imgui.h"
#include "ui/game_hud.h"

extern "C" {
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "spawner.h"
#include "ui_text.h"
}
#include "vk_scene.h"

static ActorRef g_mark = {0, ACTOR_NO_ID};
void game_hud_mark(const ActorRef *r) { g_mark = r ? *r : ActorRef{0, ACTOR_NO_ID}; }

const char *game_hud_actor_name(const char *actor) {
    static std::unordered_map<std::string, const char *> names;
    static bool filled;
    if (!filled && spawner_category_count() > 0) {
        filled = true;
        for (int c = 0; c < spawner_category_count(); c++) {
            const char *const *shown = spawner_item_names(c);
            for (int i = 0; shown && i < spawner_item_count(c); i++) names.emplace(spawner_item_actor(c, i), shown[i]);
        }
    }
    auto it = names.find(actor);
    return it != names.end() && it->second && *it->second ? it->second : actor;
}

struct Wants { int health, stamina; bool damage, gear, mark; };
static Wants wants(void) {
    if (!actors_supported()) return {};
    return {0, 0, false,
            false, cfg_bool("TOTK_ACTOR_WATCHER") && g_mark.id != ACTOR_NO_ID};
}

static VkSceneCam g_cam;
bool game_hud_live(void) {
    Wants w = wants();
    if (!w.health && !w.stamina && !w.damage && !w.gear && !w.mark) return false;
    actors_want((w.health || w.damage ? ACTORS_ENEMIES : 0) | (w.stamina || w.gear ? ACTORS_LINK : 0));
    // The game draws its world for a moment behind the end of a loading screen, so wait until it has for a while
    static uint64_t since;
    uint64_t now = plat_now_ns();
    if (!vk_scene_camera_share(&g_cam) || frame_step_world_us() < 0) since = 0;
    else if (!since) since = now;
    return since && now - since > 1800000000ull && !freecam_hide_hud_active();
}

// ---- drawing

struct Pen {
    ImDrawList *dl;
    ImFont *font;
    float s;                // screen pixels for one of the 1920 x 1080 layout
    float x, y, w, h;       // the picture in the target
    void text(float px, float py, float size, ImU32 col, const char *str) const {   // with a thin dark edge
        float o = fmaxf(1.f, size * .06f);
        ImU32 dark = IM_COL32(0, 0, 0, (int)(((col >> IM_COL32_A_SHIFT) & 255) * 200 / 255));
        for (int i = 0; i < 4; i++)
            dl->AddText(font, size, ImVec2(px + (i & 1 ? o : -o), py + (i & 2 ? o : -o)), dark, str);
        dl->AddText(font, size, ImVec2(px, py), col, str);
    }
    float width(float size, const char *str) const { return font->CalcTextSizeA(size, FLT_MAX, 0, str).x; }
    void bar(float px, float py, float bw, float bh, float part, ImU32 col) const {
        part = std::clamp(part, 0.f, 1.f);
        dl->AddRectFilled(ImVec2(px - s, py - s), ImVec2(px + bw + s, py + bh + s), IM_COL32(0, 0, 0, 170), bh * .4f);
        if (part > 0) dl->AddRectFilled(ImVec2(px, py), ImVec2(px + bw * part, py + bh), col, bh * .35f);
    }
};

// Where a place in the world is on the target; false behind the camera
static bool project(const Pen &p, const float at[3], ImVec2 *out) {
    const float *m = g_cam.vp;
    float c[4];
    for (int i = 0; i < 4; i++) c[i] = m[i * 4] * at[0] + m[i * 4 + 1] * at[1] + m[i * 4 + 2] * at[2] + m[i * 4 + 3];
    if (!(c[3] > .05f)) return false;
    *out = ImVec2(p.x + (c[0] / c[3] * .5f + .5f) * p.w, p.y + (.5f - c[1] / c[3] * .5f) * p.h);
    return true;
}

static void mark_draw(const Pen &p) {
    ActorInfo e;
    if (!actors_find(g_mark, &e)) return;
    float at[3] = {e.pos[0], e.pos[1] + .5f, e.pos[2]};
    ImVec2 c;
    bool front = project(p, at, &c);
    float pad = 40 * p.s;
    if (!front) {   // behind: at the bottom, on the side it is
        float dx = e.pos[0] - g_cam.cam_world[0], dz = e.pos[2] - g_cam.cam_world[2];
        float side = dx * -g_cam.cam_fwd[2] + dz * g_cam.cam_fwd[0];
        c = ImVec2(side > 0 ? p.x + p.w : p.x, p.y + p.h * .75f);
    }
    ImVec2 q(std::clamp(c.x, p.x + pad, p.x + p.w - pad), std::clamp(c.y, p.y + pad, p.y + p.h - pad));
    bool inside = front && q.x == c.x && q.y == c.y;
    ImU32 col = IM_COL32(120, 230, 255, 245);
    float r = (inside ? 14 : 8) * p.s;
    p.dl->AddCircle(q, r + p.s, IM_COL32(0, 0, 0, 180), 0, 5 * p.s);
    p.dl->AddCircle(q, r, col, 0, 2.5f * p.s);
    char text[128];
    snprintf(text, sizeof text, "%s  %.0f m", game_hud_actor_name(e.name), e.dist);
    float fs = 22 * p.s, w = p.width(fs, text);
    p.text(std::clamp(q.x - w / 2, p.x + 8 * p.s, p.x + p.w - w - 8 * p.s), q.y - r - fs - 6 * p.s, fs, col, text);
}

void game_hud_draw(const MenuTarget *t, float scale) {
    (void)scale;
    if (!game_hud_live()) return;
    Wants w = wants();
    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    Pen p{ImGui::GetBackgroundDrawList(), ImGui::GetFont(), 0, r[0] * t->width, r[1] * t->height, r[2] * t->width, r[3] * t->height};
    p.s = p.h / 1080.f;
    if (w.mark) mark_draw(p);
}
