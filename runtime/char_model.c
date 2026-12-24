// The player drawn as a story character: the setting coop_character, alone and in co-op. 1.4.3 only.
//
// The game does all the drawing. The mod CoopPeer has the characters' models, made fit for Link's place, and two members of the
// player's pack (tools/coop/build_mod.py, which Setup runs, explains them). Here the game is handed those:
// - it opens Link's model and gets the character's;
// - the player's pack gets the two members: one keeps a model's own proportions under Link's animations, the other keeps
//   hats and masks from hiding the character's hair and face;
// - what Link wears is not drawn. Clothes are actors that move with the player's bones, so they would be drawn over the character.
//   The game's own function for a model's visibility switches them off, at every change of clothes again.
// The game reads the player's model once, so a choice made while playing counts from the next start, and the player is told.
#include "char_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_game.h"
#include "host.h"
#include "coop_core.h"
#include "platform/platform.h"
#include "restbl.h"
#include "ui/menu.h"
#include "ui_text.h"

#define SHOW_MODEL 0x7001b87b50ull   // (model, on)
enum { ACTOR_PARTS = 0x228, ACTOR_NAME = 0x18, PART_EQUIPMENT = 0x230, PART_MODEL = 0x280, MODEL_ON = 0x9c };
// The equipment's places: 0x18 bytes each, a holder (its actor and number) and the number it had when it was put there
enum { PLACES = 12, PLACES_AT = 0xe0, PLACE_SIZE = 0x18, HOLDER_ACTOR = 0x40, HOLDER_NUMBER = 0x48 };

static char drawn[32];

static void model_name(char *out, size_t cap, const char *who, const char *end) {
    snprintf(out, cap, "Model/CoopPeer_%s.Link_RaulSkin.bfres%s", who, end);
}

static const char *chosen(void) {   // "" for Link
    if (!cfg_online() && !cfg_get("TOTK_COOP")) return "";
    const char *who = cfg_value("TOTK_COOP_CHARACTER");
    return who && strcmp(who, "link") ? who : "";
}

const char *char_model_drawn(void) { return drawn; }

int char_model_start(void) {
    const char *who = chosen();
    char file[128];
    if (!*who || !RT_V143) return 0;
    model_name(file, sizeof file, who, ".mc");
    if (!romfs_mod_file(file)) {
        rt_log("character: no mod has %s, so Link is drawn (Setup makes it with the mod CoopPeer, which has to be on)", file);
        return 0;
    }
    snprintf(drawn, sizeof drawn, "%s", who);
    rt_log("character: the player is drawn as %s", drawn);
    return 1;
}

const char *char_model_file(const char *rel) {
    static char file[128];
    if (!*drawn || strcmp(rel, "Model/Link.Link_RaulSkin.bfres.mc")) return rel;
    if (!*file) model_name(file, sizeof file, drawn, ".mc");
    return file;
}

int char_model_pack(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const names[][2] = {   // in the pack, and as the mod has it
        {"Component/AnimationParam/Player.engine__component__AnimationParam.bgyml", "CoopPeer/Player.AnimationParam.bgyml"},
        {"Component/EquipmentUserParam/Player.game__component__EquipmentUserParam.bgyml", "CoopPeer/Player.EquipmentUserParam.bgyml"}};
    PackMember members[2];
    if (!in) return 1;
    int count = 0, ok;
    for (int i = 0; i < 2; i++) {
        const char *path = romfs_mod_file(names[i][1]);
        uint64_t size = 0;
        void *data = path ? plat_file_read(path, &size) : NULL;
        if (data) members[count++] = (PackMember){names[i][0], data, (size_t)size};
        else rt_log("character: %s is missing: the character may look wrong", names[i][1]);
    }
    ok = count && pack_zs_replace("character: the player's pack", in, n, zsdic, zsdic_n, out, out_n, members, count);
    while (count) free((void *)members[--count].data);
    return ok;
}

int char_model_sizes(Restbl *table) {   // the mod's own table says what the model needs
    char file[128];
    uint32_t size;
    if (!*drawn) return 0;
    model_name(file, sizeof file, drawn, "");
    return restbl_get(table, file, &size) && restbl_raise(table, "Model/Link.Link_RaulSkin.bfres", size);
}

// ---- Link's clothes

static uint64_t follow(uint64_t at) {
    uint64_t p = 0;
    return at > 0xffff && plat_mem_read(at, &p, 8) && p > 0xffff && !(p & 7) && p < 1ull << 47 ? p : 0;
}

static uint64_t clothes_model(uint64_t holder, uint32_t number) {   // of the piece in that holder, 0 for anything but clothes
    uint32_t now = ~number;
    char name[8] = "";
    uint64_t actor = follow(holder + HOLDER_ACTOR), parts = actor ? follow(actor + ACTOR_PARTS) : 0, text = 0;
    if (!parts || !plat_mem_read(holder + HOLDER_NUMBER, &now, 4) || now != number) return 0;
    if (!plat_mem_read(actor + ACTOR_NAME, &text, 8) || !text || !plat_mem_read(text, name, 6) || strcmp(name, "Armor_")) return 0;
    return follow(parts + PART_MODEL);
}

static void hide_clothes(Cpu *c) {
    static struct { uint64_t holder, model; uint32_t number; } known[PLACES];   // so that most frames only look at the flag
    uint64_t player = game_player_actor(), parts = player ? follow(player + ACTOR_PARTS) : 0, equipment = parts ? follow(parts + PART_EQUIPMENT) : 0;
    uint8_t places[PLACES * PLACE_SIZE], on;
    if (!equipment || !plat_mem_read(equipment + PLACES_AT, places, sizeof places)) return;
    for (int i = 0; i < PLACES; i++) {
        uint64_t holder;
        uint32_t number, now = 0;
        memcpy(&holder, places + i * PLACE_SIZE + 8, 8), memcpy(&number, places + i * PLACE_SIZE + 16, 4);
        if (!holder || number == UINT32_MAX) continue;
        if (known[i].holder != holder || known[i].number != number || !known[i].model)
            known[i].holder = holder, known[i].number = number, known[i].model = clothes_model(holder, number);
        if (!known[i].model || !plat_mem_read(holder + HOLDER_NUMBER, &now, 4) || now != number) continue;
        if (plat_mem_read(known[i].model + MODEL_ON, &on, 1) && on) rt_call(c, SHOW_MODEL, 2, known[i].model, (uint64_t)0);
    }
}

void char_model_tick(Cpu *c) {
    static char told[sizeof drawn];
    static int started;
    if (!RT_V143) return;
    if (!started) started = 1, snprintf(told, sizeof told, "%s", chosen());
    if (*drawn) hide_clothes(c);
    if (!strcmp(told, chosen())) return;
    snprintf(told, sizeof told, "%s", chosen());
    if (strcmp(told, drawn)) menu_toast(UI_CHAR_RESTART, 5000);
}
