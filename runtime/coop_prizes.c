// Prizes that exist once, and mined ores, for every player.
//
// Some prizes are handed out by an event that remembers it in a saved flag: minigame tiers, the Yiga hostages' thanks, the
// stables' horse gear. The session shares those flags, so after one player's win nobody else could get theirs. Therefore: when
// such a flag is set here, by whomever and whenever, and this player never had the item, they get it. That also covers what was
// won before co-op. A flag must hold for two looks, as the winner's own event sets it a moment before it gives the prize. Rupees
// leave no trace to go by, so only a win that comes in while this game's own flag is still clear pays them.
//
// Ores: when another player breaks a deposit, a copy of what it gave comes into this pouch (coop_drops.c). Only live, and
// only what fits, as when picking it up.
#include <stdio.h>
#include <string.h>

#include "coop_game.h"
#include "coop_rewards.h"
#include "cpu.h"
#include "host.h"
#include "platform/platform.h"

// The flags are the game's names. A quest counts from its end. pending: while one of these is set, the winner's pouch was full
// and the prize waits at its giver.
#define SKY_PENDING(n) {"MiniGame_SkyIsland000" n "_ArmorNotReceived", "MiniGame_SkyIsland000" n "_ArmorAndZonaniumNotReceived"}
static const struct { const char *flag, *item; int is_quest, rupees; const char *pending[2]; } prizes[] = {
    // sky diving: the Glide set
    {"SkyIsland0001_ArmorGet", .item = "Armor_1006_Upper", .pending = SKY_PENDING("1")},
    {"SkyIsland0002_ArmorGet", .item = "Armor_1006_Lower", .pending = SKY_PENDING("2")},
    {"SkyIsland0003_ArmorGet", .item = "Armor_1006_Head", .pending = SKY_PENDING("3")},
    // shield surfing, one for each time
    {"ShieldSurfing_Reward1_Get", .item = "Weapon_Shield_001"}, {"ShieldSurfing_Reward2_Get", .item = "Weapon_Shield_031"},
    {"ShieldSurfing_Reward3_Get", .item = "Weapon_Shield_034"}, {"ShieldSurfing_Reward4_Get", .item = "Weapon_Shield_032"},
    {"ShieldSurfing_Reward5_Get", .item = "Weapon_Shield_035"}, {"ShieldSurfing_Reward6_Get", .item = "Weapon_Shield_042"},
    {"ShieldSurfing_Reward7_Get", .item = "Weapon_Shield_002"}, {"ShieldSurfing_Reward8_Get", .item = "Weapon_Shield_003"},
    {"ShieldSurfing_Reward9_Get", .item = "Weapon_Shield_022"},
    // the Yiga base, the desert race, the ball game, the sky rings
    {"SecretBase_MiniGame_Rank1Reward", .item = "Obj_SubstituteCloth_06"}, {"SecretBase_MiniGame_Rank2Reward", .item = "Obj_HiddenScroll_00"},
    {"SecretBase_MiniGame_Rank3Reward", .item = "Armor_115_Head"}, {"Circuit_Desert_GoodResult", .item = "Obj_SubstituteCloth_02"},
    {"BallBring_MiniGame_GetGold", .rupees = 300}, {"Hebra_SkyRingChallenge_MiniGame_GotExpertPerfectPrize", .rupees = 300},
    // freed hostages: the Yiga set
    {"FirstPlateauBase_IsGetReward", .item = "Armor_1300_Head"}, {"CaveBase_IsGetReward", .item = "Armor_1300_Lower"},
    {"AkkareBase_IsGetReward", .item = "Armor_1300_Upper"},
    // the newspaper: the Froggy set
    {"NewsPaper_BodyArmor_Presented", .item = "Armor_1046_Upper"}, {"NewsPaper_FootArmor_Presented", .item = "Armor_1046_Lower"},
    {"NewsPaper_Mitsuba", .item = "Armor_1046_Head", .is_quest = 1},
    // quests whose reward is not always the same: Zora Armor, Bokoblin Mask
    {"RepairArmor", .item = "Armor_006_Upper", .is_quest = 1}, {"NushiShop_Tutorial", .item = "Armor_022_Head", .is_quest = 1},
    // the stables' points (the first one is spelled that way in the game)
    {"HouseInn_GetUmayadoWagon", .item = "GameRomHorseSaddle_07"},
    {"HorseInn_GetSaddleReins_01", .item = "GameRomHorseSaddle_01"}, {"HorseInn_GetSaddleReins_01", .item = "GameRomHorseReins_01"},
    {"HorseInn_GetSaddleReins_02", .item = "GameRomHorseSaddle_03"}, {"HorseInn_GetSaddleReins_02", .item = "GameRomHorseReins_03"},
    {"HorseInn_GetSaddleReins_03", .item = "GameRomHorseSaddle_05"}, {"HorseInn_GetSaddleReins_03", .item = "GameRomHorseReins_05"},
};
enum { PRIZES = sizeof prizes / sizeof *prizes, LOOK_MS = 5000, ORES = 64, ORE_GAP_MS = 700 };
static uint8_t was_won[PRIZES];
static int rupees_owed;   // atomic: the network thread adds

static int is_set(const char *flag) { return flag && game_flag_get(game_flag_hash(flag)) == 1; }

void coop_rewards_minigame_won(uint32_t flag) {
    for (int i = 0; i < PRIZES; i++)
        if (prizes[i].rupees && game_flag_hash(prizes[i].flag) == flag)
            __atomic_add_fetch(&rupees_owed, prizes[i].rupees, __ATOMIC_RELAXED);
}

static int give_prize(Cpu *c, uint64_t now) {
    static uint64_t next, told;
    int rupees = __atomic_exchange_n(&rupees_owed, 0, __ATOMIC_RELAXED);
    if (rupees) {
        coop_rewards_rupees(c, rupees);
        rt_log("coop: prizes: %d rupees for another player's win", rupees);
        return 1;
    }
    if (now < next) return 0;
    next = now + LOOK_MS;
    for (int i = 0; i < PRIZES; i++) {
        const char *item = prizes[i].item;
        if (!item) continue;
        int won = prizes[i].is_quest ? coop_progress_quest_state(game_flag_hash(prizes[i].flag)) == 1 : is_set(prizes[i].flag);
        int before = was_won[i];
        was_won[i] = (uint8_t)won;
        if (!won || !before || coop_rewards_had(item) || is_set(prizes[i].pending[0]) || is_set(prizes[i].pending[1])) continue;
        if (!coop_rewards_pouch_room(c, item, 1)) {
            if (now - told > 60000) told = now, rt_log("coop: prizes: %s waits for room in the pouch", item);
            continue;
        }
        coop_progress_give(c, item, 1);
        coop_rewards_mark_had(item);
        rt_log("coop: prizes: %s (%s)", item, prizes[i].flag);
        return 1;   // the next one at the next look
    }
    return 0;
}

// ---- ores
static PlatMutex ore_lock = PLAT_MUTEX_INIT;
static struct { char item[48]; int n; } ore[ORES];   // first come, first given
static int nores;

void coop_rewards_ore(const char *item, int n, unsigned long long from) {
    int i = 0;
    plat_mutex_lock(&ore_lock);
    while (i < nores && strcmp(ore[i].item, item)) i++;   // more of what waits: one notice for all
    if (i < ORES) {
        if (i == nores) nores++, ore[i].n = 0, snprintf(ore[i].item, sizeof ore[i].item, "%s", item);
        ore[i].n += n;
    }
    plat_mutex_unlock(&ore_lock);
    rt_log("coop: ores: %s x%d mined by another player (%016llx)%s", item, n, from, i < ORES ? "" : ": too many wait, left out");
}

static void give_ore(Cpu *c, uint64_t now) {
    static uint64_t next;
    char item[48];
    int n = 0;
    if (now < next || !__atomic_load_n(&nores, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&ore_lock);
    if (nores) {
        n = ore[0].n, memcpy(item, ore[0].item, sizeof item);
        memmove(ore, ore + 1, (size_t)--nores * sizeof *ore);
    }
    plat_mutex_unlock(&ore_lock);
    if (!n) return;
    int fits = coop_rewards_pouch_room(c, item, n);
    if (fits) coop_progress_give(c, item, n), next = now + ORE_GAP_MS;
    rt_log("coop: ores: %s x%d %s", item, n, fits ? "given" : "left out: no room in the pouch");
}

int coop_prizes_tick(Cpu *c) {
    uint64_t now = plat_now_ms();
    if (give_prize(c, now)) return 1;
    give_ore(c, now);
    return 0;
}
