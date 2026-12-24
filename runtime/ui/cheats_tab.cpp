// The Cheats tab of the in-game menu: the port's own switches first (native_cheats.c, docs/cheats-native.md), each a
// code patch set it switches live, then the cheats of the mods' cheat files (cheats.c): a heading per mod in the Mods
// tab's order, a row per cheat in file order and a line per group label of the file; a cheat that cannot be switched
// here is greyed out with the reason. While code cheats wait for a rebuild, a row on top restarts the game into it.
// On top, Link and enemies (player_cheats.c), then the World group (world_env.c): time of day, weather and the Blood Moon's sky; then the Spawn group
// (spawner.c): the actor spawner.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "cheats.h"
#include "spawner.h"
#include "native_cheats.h"
#include "player_cheats.h"
#include "ui_text.h"
#include "world_env.h"
}

// The texts of the native switches, in native_cheats.h's order: one line per switch, and the same order the patch sets
// are declared in (recomp/patches-v121.txt for 1.2.1, patches-v143.txt for 1.4.3). A switch added there without a text
// here shows the "not in this build" pair rather than an empty row.
static void native_texts(int i, UiTextId *label, UiTextId *desc) {
    switch (i) {
    case 0: *label = UI_MENU_NATIVE_ARROWS, *desc = UI_MENU_NATIVE_ARROWS_DESC; break;
    case 1: *label = UI_MENU_NATIVE_HEALTH, *desc = UI_MENU_NATIVE_HEALTH_DESC; break;
    case 2: *label = UI_MENU_NATIVE_DURABILITY, *desc = UI_MENU_NATIVE_DURABILITY_DESC; break;
    case 3: *label = UI_MENU_NATIVE_STAMINA, *desc = UI_MENU_NATIVE_STAMINA_DESC; break;
    case 4: *label = UI_MENU_NATIVE_ZONAI, *desc = UI_MENU_NATIVE_ZONAI_DESC; break;
    case 5: *label = UI_MENU_NATIVE_FOOD, *desc = UI_MENU_NATIVE_FOOD_DESC; break;
    case 6: *label = UI_MENU_NATIVE_SHOPPING, *desc = UI_MENU_NATIVE_SHOPPING_DESC; break;
    case 7: *label = UI_MENU_NATIVE_BATTERY, *desc = UI_MENU_NATIVE_BATTERY_DESC; break;
    case 8: *label = UI_MENU_NATIVE_TIMESTOP, *desc = UI_MENU_NATIVE_TIMESTOP_DESC; break;
    case 9: *label = UI_MENU_NATIVE_FALL, *desc = UI_MENU_NATIVE_FALL_DESC; break;
    case 10: *label = UI_MENU_NATIVE_STEALTH, *desc = UI_MENU_NATIVE_STEALTH_DESC; break;
    case 11: *label = UI_MENU_NATIVE_AMIIBO, *desc = UI_MENU_NATIVE_AMIIBO_DESC; break;
    case 12: *label = UI_MENU_NATIVE_HORSE_STAMINA, *desc = UI_MENU_NATIVE_HORSE_STAMINA_DESC; break;
    case 13: *label = UI_MENU_NATIVE_TEMPERATURE, *desc = UI_MENU_NATIVE_TEMPERATURE_DESC; break;
    case 14: *label = UI_MENU_NATIVE_GLOOM, *desc = UI_MENU_NATIVE_GLOOM_DESC; break;
    case 15: *label = UI_MENU_NATIVE_SAGE_CD, *desc = UI_MENU_NATIVE_SAGE_CD_DESC; break;
    case 16: *label = UI_MENU_NATIVE_WEAPON_CHARGE, *desc = UI_MENU_NATIVE_WEAPON_CHARGE_DESC; break;
    case 17: *label = UI_MENU_NATIVE_BOW_CHARGE, *desc = UI_MENU_NATIVE_BOW_CHARGE_DESC; break;
    case 18: *label = UI_MENU_NATIVE_QUICKFIRE, *desc = UI_MENU_NATIVE_QUICKFIRE_DESC; break;
    case 19: *label = UI_MENU_NATIVE_SWORD_BEAM, *desc = UI_MENU_NATIVE_SWORD_BEAM_DESC; break;
    case 20: *label = UI_MENU_NATIVE_NO_SLIP, *desc = UI_MENU_NATIVE_NO_SLIP_DESC; break;
    case 21: *label = UI_MENU_NATIVE_CLIMB_SPEED, *desc = UI_MENU_NATIVE_CLIMB_SPEED_DESC; break;
    case 22: *label = UI_MENU_NATIVE_SWIM_SPEED, *desc = UI_MENU_NATIVE_SWIM_SPEED_DESC; break;
    case 23: *label = UI_MENU_NATIVE_DIVE_BOOST, *desc = UI_MENU_NATIVE_DIVE_BOOST_DESC; break;
    case 24: *label = UI_MENU_NATIVE_JUMP_HIGHER, *desc = UI_MENU_NATIVE_JUMP_HIGHER_DESC; break;
    case 25: *label = UI_MENU_NATIVE_ALWAYS_RUN, *desc = UI_MENU_NATIVE_ALWAYS_RUN_DESC; break;
    case 26: *label = UI_MENU_NATIVE_ZONAI_DURATION, *desc = UI_MENU_NATIVE_ZONAI_DURATION_DESC; break;
    case 27: *label = UI_MENU_NATIVE_BUFF_TIMER, *desc = UI_MENU_NATIVE_BUFF_TIMER_DESC; break;
    case 28: *label = UI_MENU_NATIVE_FREE_UPGRADES, *desc = UI_MENU_NATIVE_FREE_UPGRADES_DESC; break;
    case 29: *label = UI_MENU_NATIVE_SHOW_SHRINES, *desc = UI_MENU_NATIVE_SHOW_SHRINES_DESC; break;
    case 30: *label = UI_MENU_NATIVE_SHOW_KOROKS, *desc = UI_MENU_NATIVE_SHOW_KOROKS_DESC; break;
    case 31: *label = UI_MENU_NATIVE_ZONAI_LIMIT, *desc = UI_MENU_NATIVE_ZONAI_LIMIT_DESC; break;
    case 32: *label = UI_MENU_NATIVE_BLOOD_MOON, *desc = UI_MENU_NATIVE_BLOOD_MOON_DESC; break;
    case 33: *label = UI_MENU_NATIVE_SHIELD_SURF, *desc = UI_MENU_NATIVE_SHIELD_SURF_DESC; break;
    case 34: *label = UI_MENU_NATIVE_FAIRIES, *desc = UI_MENU_NATIVE_FAIRIES_DESC; break;
    case 35: *label = UI_MENU_NATIVE_NO_FAIRY, *desc = UI_MENU_NATIVE_NO_FAIRY_DESC; break;
    case 36: *label = UI_MENU_NATIVE_ARROW_MATERIALS, *desc = UI_MENU_NATIVE_ARROW_MATERIALS_DESC; break;
    default: *label = UI_MENU_NATIVE_UNAVAILABLE, *desc = UI_MENU_NATIVE_UNAVAILABLE_DESC; break;
    }
}

// The multi-value switches, in native_cheats.c's choice table order: a selector row (option_rows.h opt_choice_text)
static void native_choice_texts(int i, UiTextId *label, UiTextId *desc) {
    switch (i) {
    case 0: *label = UI_MENU_NATIVE_GLIDER, *desc = UI_MENU_NATIVE_GLIDER_DESC; break;
    case 1: *label = UI_MENU_NATIVE_PICKUP, *desc = UI_MENU_NATIVE_PICKUP_DESC; break;
    case 2: *label = UI_MENU_NATIVE_AMIIBO_DROPS, *desc = UI_MENU_NATIVE_AMIIBO_DROPS_DESC; break;
    case 3: *label = UI_MENU_NATIVE_ATTACK_SPEED, *desc = UI_MENU_NATIVE_ATTACK_SPEED_DESC; break;
    case 4: *label = UI_MENU_NATIVE_DAY_LENGTH, *desc = UI_MENU_NATIVE_DAY_LENGTH_DESC; break;
    default: *label = UI_MENU_NATIVE_UNAVAILABLE, *desc = UI_MENU_NATIVE_UNAVAILABLE_DESC; break;
    }
}

// The World group: three settings world_env.c applies on the game thread. The hours are named as a clock shows them.
static void world_rows(void) {
    opt_group(UI_MENU_WORLD_GROUP);
    static char hours[24][8];
    static const char *values[26], *names[26];
    values[0] = "game", names[0] = menu_text(UI_MENU_WORLD_TIME_GAME);
    values[1] = "hold", names[1] = menu_text(UI_MENU_WORLD_TIME_HOLD);
    for (int h = 0; h < 24; h++) {
        static char nums[24][4];
        snprintf(nums[h], sizeof nums[h], "%d", h);
        snprintf(hours[h], sizeof hours[h], "%02d:00", h);
        values[2 + h] = nums[h], names[2 + h] = hours[h];
    }
    bool ok = world_env_supported();
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice_list("TOTK_WORLD_TIME", UI_MENU_WORLD_TIME, values, names, 26, UI_MENU_WORLD_TIME_DESC);
    static const UiTextId weathers[] = {UI_MENU_WORLD_WEATHER_GAME, UI_MENU_WORLD_WEATHER_CLEAR,
                                        UI_MENU_WORLD_WEATHER_CLOUDY, UI_MENU_WORLD_WEATHER_RAIN,
                                        UI_MENU_WORLD_WEATHER_HEAVY_RAIN, UI_MENU_WORLD_WEATHER_SNOW,
                                        UI_MENU_WORLD_WEATHER_HEAVY_SNOW, UI_MENU_WORLD_WEATHER_THUNDERSTORM,
                                        UI_MENU_WORLD_WEATHER_THUNDER_RAIN, UI_MENU_WORLD_WEATHER_SUNSHOWER};
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice("TOTK_WORLD_WEATHER", UI_MENU_WORLD_WEATHER, weathers, 10, UI_MENU_WORLD_WEATHER_DESC);
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_slider("TOTK_WORLD_BLOOD_SKY", UI_MENU_WORLD_BLOOD_SKY, 0, 100, UI_MENU_WORLD_BLOOD_SKY_DESC, 10, "%.0f %%");
}

// One of Link's values: the slider shows what he has (now, in the slider's unit) and a move asks for unit times as much.
// It is applied on Link's next step, which waits while the menu holds the game, so the row keeps the asked value until
// Link's own changes.
static void link_value_row(int slot, const char *id, UiTextId label, UiTextId desc, PlayerCheat what, bool known,
                           float now, float lo, float hi, float step, const char *fmt, float unit) {
    static struct { bool held; float from, value; } rows[4];
    auto &r = rows[slot];
    if (!r.held || now != r.from) r.held = false, r.value = now;
    if (!known) opt_disable_next(UI_MENU_LINK_NO_SAVE);
    if (opt_slider_text(id, menu_text(label), &r.value, now, lo, hi, menu_text(desc), step, fmt, "") && known) {
        r.held = true, r.from = now;
        player_cheats_request(what, r.value * unit);
    }
}

// The Link and enemies group (player_cheats.c)
static void link_rows(void) {
    opt_group(UI_MENU_LINK_GROUP);
    bool ok = player_cheats_supported();
    auto need = [&] { if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE); };
    need();
    opt_slider("TOTK_CHEAT_DAMAGE", UI_MENU_LINK_DEALT, 0.1f, 100, UI_MENU_LINK_DEALT_DESC, 0.1f, "%.1fx");
    need();
    opt_slider("TOTK_DAMAGE_TAKEN", UI_MENU_LINK_TAKEN, 0, 10, UI_MENU_LINK_TAKEN_DESC, 0.1f, "%.1fx");
    need();
    opt_slider("TOTK_HEALTH_REGEN", UI_MENU_LINK_REGEN, 0, 40, UI_MENU_LINK_REGEN_DESC, 0.25f, "%.2f");
    if (ok && cfg_double("TOTK_HEALTH_REGEN") > 0)
        opt_slider("TOTK_HEALTH_REGEN_DELAY", UI_MENU_LINK_REGEN_DELAY, 0, 60, UI_MENU_LINK_REGEN_DELAY_DESC, 1, "%.0f s");
    need();
    opt_slider("TOTK_DROP_COPIES", UI_MENU_LINK_DROP, 0, 20, UI_MENU_LINK_DROP_DESC, 1, "%.0f");
    if (!ok) return;
    PlayerStats s = {};
    bool known = player_cheats_stats(&s) != 0;
    float full = known ? (s.max_life - s.broken) / 4.f : 3, wheels = known && s.max_stamina > 0 ? s.max_stamina / 1000 : 1;
    link_value_row(0, "##link_hearts", UI_MENU_LINK_HEARTS, UI_MENU_LINK_HEARTS_DESC, PC_LIFE, known, s.life / 4.f,
                   0.25f, full, 0.25f, "%.2f", 4);
    link_value_row(1, "##link_max_hearts", UI_MENU_LINK_MAX_HEARTS, UI_MENU_LINK_MAX_HEARTS_DESC, PC_MAX_LIFE, known,
                   s.max_life / 4.f, 3, 40, 1, "%.0f", 4);
    link_value_row(2, "##link_stamina", UI_MENU_LINK_STAMINA, UI_MENU_LINK_STAMINA_DESC, PC_STAMINA,
                   known && s.max_stamina > 0, s.stamina / 1000, 0, wheels, 0.1f, "%.1f", 1000);
    link_value_row(3, "##link_max_stamina", UI_MENU_LINK_MAX_STAMINA, UI_MENU_LINK_MAX_STAMINA_DESC, PC_MAX_STAMINA,
                   known && s.max_stamina > 0, wheels, 1, 3, 0.2f, "%.1f", 1000);
    static const struct { const char *id; UiTextId label, desc; PlayerCheat what; } buttons[] = {
        {"##link_heal", UI_MENU_LINK_HEAL, UI_MENU_LINK_HEAL_DESC, PC_HEAL},
        {"##link_kill", UI_MENU_LINK_KILL, UI_MENU_LINK_KILL_DESC, PC_KILL},
        {"##link_enemies", UI_MENU_LINK_ENEMIES, UI_MENU_LINK_ENEMIES_DESC, PC_ENEMIES},
    };
    for (const auto &b : buttons) {
        if (!known) opt_disable_next(UI_MENU_LINK_NO_SAVE);
        if (opt_button(b.id, b.label, b.desc) && known) player_cheats_request(b.what, 0);
    }
}

// The Spawn group: a category and an actor from the spawner's list (spawn_list.c), the count and
// distance (settings), the gear (for this session: the spawn-again key repeats the last spawn with its own),
// then Spawn now, a row an actor name is typed into, and Take away.
static const struct { const char *id; UiTextId name; } spawn_cats[] = {
    {"enemies", UI_MENU_SPAWN_CAT_ENEMIES}, {"weapons", UI_MENU_SPAWN_CAT_WEAPONS}, {"bows", UI_MENU_SPAWN_CAT_BOWS},
    {"shields", UI_MENU_SPAWN_CAT_SHIELDS}, {"food", UI_MENU_SPAWN_CAT_FOOD}, {"materials", UI_MENU_SPAWN_CAT_MATERIALS},
    {"zonai", UI_MENU_SPAWN_CAT_ZONAI}, {"animals", UI_MENU_SPAWN_CAT_ANIMALS}, {"armor", UI_MENU_SPAWN_CAT_ARMOR},
    {"objects", UI_MENU_SPAWN_CAT_OBJECTS}, {"mods", UI_MENU_SPAWN_CAT_MODS},
};

static int spawn_cat_index(const char *id) {
    for (int c = 0, n = spawner_category_count(); c < n; c++)
        if (!strcmp(spawner_category(c), id)) return c;
    return -1;
}

// One gear row: "None", then the names of category id. *sel: 0 none, else the item + 1; out gets the chosen actor.
static void spawn_gear_row(int slot, const char *row, UiTextId label, UiTextId desc, const char *id, int *sel, char *out,
                           size_t cap) {
    int c = spawn_cat_index(id), n = spawner_item_count(c);
    static const char **lists[4];   // a list per row (slot), kept: the spawn list does not change while running
    static int list_n[4];
    if (!lists[slot] || list_n[slot] != n + 1) {
        free(lists[slot]);
        lists[slot] = (const char **)calloc((size_t)n + 1, sizeof(char *));
        if (!lists[slot]) return;
        list_n[slot] = n + 1;
        lists[slot][0] = menu_text(UI_MENU_SPAWN_NONE);
        for (int i = 0; i < n; i++) lists[slot][i + 1] = spawner_item_names(c)[i];
    }
    opt_pick_text(row, menu_text(label), lists[slot], n + 1, sel, menu_text(desc));
    snprintf(out, cap, "%s", *sel > 0 ? spawner_item_actor(c, *sel - 1) : "");
}

static void spawn_rows(void) {
    opt_group(UI_MENU_SPAWN_GROUP);
    if (!spawner_supported()) {
        opt_text(UI_MENU_SPAWN_UNAVAILABLE);
        return;
    }
    static int cat, item, sel[4];
    static SpawnGear gear;
    static const char *cat_names[16];
    int nc = spawner_category_count();
    if (nc > 16) nc = 16;
    if (!nc) opt_text(UI_MENU_SPAWN_NO_LIST, true);
    else {
        for (int c = 0; c < nc; c++) {
            cat_names[c] = spawner_category(c);
            for (const auto &k : spawn_cats)
                if (!strcmp(k.id, spawner_category(c))) cat_names[c] = menu_text(k.name);
        }
        int was = cat;
        opt_pick_text("##spawn_cat", menu_text(UI_MENU_SPAWN_CATEGORY), cat_names, nc, &cat,
                      menu_text(UI_MENU_SPAWN_CATEGORY_DESC));
        if (cat != was) item = 0;
        // under the name: the actor, and the mod that adds it
        static char note[340];
        const char *mod = spawner_item_mod(cat, item);
        snprintf(note, sizeof note, *mod ? "%s (%s)" : "%s", spawner_item_actor(cat, item), mod);
        opt_pick_text("##spawn_actor", menu_text(UI_MENU_SPAWN_ACTOR), spawner_item_names(cat), spawner_item_count(cat),
                      &item, menu_text(UI_MENU_SPAWN_ACTOR_DESC), note);
    }
    opt_number_entry("##spawn_count", "TOTK_SPAWN_COUNT", UI_MENU_SPAWN_COUNT, UI_MENU_SPAWN_COUNT_DESC, 1, 20,
                     cfg_int("TOTK_SPAWN_COUNT"));
    opt_number_entry("##spawn_distance", "TOTK_SPAWN_DISTANCE", UI_MENU_SPAWN_DISTANCE, UI_MENU_SPAWN_DISTANCE_DESC, 1,
                     30, cfg_int("TOTK_SPAWN_DISTANCE"), "%d m");
    if (nc) {
        spawn_gear_row(0, "##spawn_weapon", UI_MENU_SPAWN_WEAPON, UI_MENU_SPAWN_WEAPON_DESC, "weapons", &sel[0], gear.weapon,
                       sizeof gear.weapon);
        spawn_gear_row(1, "##spawn_shield", UI_MENU_SPAWN_SHIELD, UI_MENU_SPAWN_SHIELD_DESC, "shields", &sel[1], gear.shield,
                       sizeof gear.shield);
        spawn_gear_row(2, "##spawn_bow", UI_MENU_SPAWN_BOW, UI_MENU_SPAWN_BOW_DESC, "bows", &sel[2], gear.bow, sizeof gear.bow);
        spawn_gear_row(3, "##spawn_fuse", UI_MENU_SPAWN_FUSE, UI_MENU_SPAWN_FUSE_DESC, "materials", &sel[3], gear.fuse,
                       sizeof gear.fuse);
        if (opt_button("##spawn_go", UI_MENU_SPAWN_GO, UI_MENU_SPAWN_GO_DESC))
            spawner_request(spawner_item_actor(cat, item), &gear);
    }
    static char typed[72], shown[72];
    if (opt_typed_row("##spawn_name", UI_MENU_SPAWN_NAME, UI_MENU_SPAWN_NAME_DESC, shown, OPT_ACCEPT_NAME "_", typed,
                      sizeof typed)) {
        snprintf(shown, sizeof shown, "%s", typed);
        spawner_request(typed, &gear);
    }
    if (opt_button("##spawn_remove", UI_MENU_SPAWN_REMOVE, UI_MENU_SPAWN_REMOVE_DESC)) spawner_remove_all();
    static char line[320], actor[64];
    int n;
    unsigned result;
    int code = spawner_status(&n, &result, actor, sizeof actor);
    snprintf(line, sizeof line, menu_text(UI_MENU_SPAWN_ALIVE), spawner_alive());
    opt_text_str(line);
    static const UiTextId said[] = {UI_MENU_SPAWN_ALIVE, UI_MENU_SPAWN_ST_MADE, UI_MENU_SPAWN_ST_REFUSED,
                                    UI_MENU_SPAWN_ST_NO_SAVE, UI_MENU_SPAWN_ST_REMOVED, UI_MENU_SPAWN_ST_NO_MANAGER};
    if (code > 0 && code < (int)(sizeof said / sizeof *said)) {
        // the shown name when the list knows the actor
        const char *name = actor;
        for (int c = 0, nc2 = spawner_category_count(); c < nc2 && name == actor; c++)
            for (int i = 0, ni = spawner_item_count(c); i < ni; i++)
                if (!strcmp(spawner_item_actor(c, i), actor)) { name = spawner_item_names(c)[i]; break; }
        if (code == SPAWN_REMOVED) snprintf(line, sizeof line, menu_text(said[code]), n);   // a number alone
        else if (code == SPAWN_NO_SAVE || code == SPAWN_NO_MANAGER) snprintf(line, sizeof line, menu_text(said[code]), name);
        else snprintf(line, sizeof line, menu_text(said[code]), name, code == SPAWN_REFUSED ? (int)result : n);
        opt_text_str(line, code == SPAWN_REFUSED || code == SPAWN_NO_MANAGER);
    }
}

// Returns true when "Rebuild the game now" was chosen: the menu then asks to restart (ui/menu.cpp restart_confirm).
extern "C" bool tab_cheats(float scale) {
    opt_begin("##cheats", scale);
    link_rows();
    world_rows();
    spawn_rows();
    static char line[512], desc[768], buttons[192];
    int n = cheats_count(), nn = native_cheats_count();
    if (!n && !nn) {
        snprintf(line, sizeof line, menu_text(UI_MENU_CHEATS_NONE), cheats_file()[0] ? cheats_file() : "<build id>.txt");
        opt_text_str(line);
        opt_end();
        return false;
    }
    bool rebuild =
        cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC);
    if (nn) {
        opt_group_text(menu_text(UI_MENU_NATIVE_GROUP));
        for (int i = 0; i < nn; i++) {
            UiTextId label, text;
            native_texts(i, &label, &text);
            // A game version's build without the set: greyed out, so a row that cannot work does not look like a switch
            // that does nothing.
            if (!native_cheats_live(i)) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
            snprintf(desc, sizeof desc, "%s", menu_text(text));
            if (opt_toggle_text(native_cheats_key(i), menu_text(label), desc, native_cheats_on(i) != 0)) {
                native_cheats_set(i, !native_cheats_on(i));
                opt_save_soon();
            }
        }
        // The multi-value switches: one selector row per effect; picking a variant switches its set and the others off
        for (int i = 0, nc = native_cheats_choice_count(); i < nc; i++) {
            UiTextId label, text;
            native_choice_texts(i, &label, &text);
            if (!native_cheats_choice_live(i)) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
            const char *values[8], *names[8];
            int n = native_cheats_choice_n(i);
            if (n > 8) n = 8;
            for (int j = 0; j < n; j++) {
                values[j] = native_cheats_choice_value(i, j);
                names[j] = native_cheats_choice_label(i, j);
            }
            snprintf(desc, sizeof desc, "%s", menu_text(text));
            opt_choice_text(native_cheats_choice_key(i), menu_text(label), values, names, n, desc, -1);
        }
    }
    if (!n) {
        opt_end();
        return rebuild;
    }
    for (int i = 0; i < n; i++) {
        const CheatInfo *c = cheats_info(i);
        // A mod's copy of a live native switch: hidden, so the two identical switches cannot be confused (the boot log
        // names each hidden one, and native_cheats.c turns its switch off).
        if (c->kind != CHEAT_HEADING && native_cheats_hides(c->name)) continue;
        if (!i || strcmp(c->mod, cheats_info(i - 1)->mod)) {
            int listed = 0;
            for (int j = i; j < n && !strcmp(cheats_info(j)->mod, c->mod); j++)
                listed += cheats_info(j)->kind != CHEAT_HEADING && !native_cheats_hides(cheats_info(j)->name);
            if (!listed) continue;   // every cheat of this mod is hidden: no heading for an empty list
            snprintf(line, sizeof line, menu_text(UI_MENU_CHEATS_MOD), c->mod, listed);
            opt_group_text(line);
        }
        UiTextId text = UI_MENU_CHEAT_CODE_DESC;
        switch (c->kind) {
        case CHEAT_HEADING:
            if (!strstr(c->name, "TID=")) opt_text_str(c->name);   // the file's title line only names the game
            continue;
        case CHEAT_CODE: break;
        case CHEAT_KEY: text = UI_MENU_CHEAT_KEY_DESC; break;
        case CHEAT_DATA: text = UI_MENU_CHEAT_DATA_DESC; break;
        case CHEAT_MASTER: text = UI_MENU_CHEAT_MASTER_DESC, opt_disable_next(UI_MENU_CHEAT_MASTER); break;
        case CHEAT_RESTORE: text = UI_MENU_CHEAT_RESTORE_DESC, opt_disable_next(UI_MENU_CHEAT_RESTORE); break;
        case CHEAT_REBUILD: text = UI_MENU_CHEAT_REBUILD_DESC, opt_disable_next(UI_MENU_CHEAT_REBUILD); break;
        case CHEAT_UNSUPPORTED:
            text = UI_MENU_CHEAT_UNSUPPORTED_DESC, opt_disable_next(UI_MENU_CHEAT_UNSUPPORTED);
            break;
        }
        if (c->kind == CHEAT_KEY)
            snprintf(desc, sizeof desc, menu_text(text), cheats_buttons(c->buttons, buttons, sizeof buttons));
        else if (c->kind == CHEAT_UNSUPPORTED)
            snprintf(desc, sizeof desc, "%s %s", menu_text(text), c->note);
        else
            snprintf(desc, sizeof desc, "%s", menu_text(text));
        if (opt_toggle_text(c->key, c->name, desc, cheats_on(i) != 0)) {
            cheats_set(i, !cheats_on(i));
            opt_save_soon();
        }
    }
    opt_end();
    return rebuild;
}
