// Actors menu page (Dear ImGui): the actor watcher, a live list of every actor the game has loaded with a search, a type
// filter and sorting, and for the chosen one its place, a marker on the screen (ui/game_hud.cpp) and the tools of
// actor_tools.c. The list keeps handles (ActorRef), so a row whose actor is gone does nothing.
#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include "imgui.h"
#include "ui/actor_page.h"
#include "ui/game_hud.h"
#include "ui/option_rows.h"

extern "C" {
#include "actor_tools.h"
#include "cfg.h"
#include "host.h"
#include "ui_text.h"
}

static char g_find[64];
static bool g_find_active;
static int g_kind = -1;   // -1 every type
static ActorInfo g_pick;
static bool g_have_pick;
static float g_to[3];

bool actor_page_typing(void) { bool was = g_find_active; g_find_active = false; return was; }

void actor_page_tick(void) {
    static bool was;
    bool on = cfg_bool("TOTK_ACTOR_WATCHER") != 0;
    if (was && !on) {
        actor_tools_release_all();
        game_hud_mark(nullptr);
        g_have_pick = false;
    }
    was = on;
}

static const UiTextId kKinds[ACTOR_KINDS] = {UI_MENU_ACTORS_ENEMIES, UI_MENU_ACTORS_PEOPLE,  UI_MENU_ACTORS_ANIMALS,
                                             UI_MENU_ACTORS_GEAR,    UI_MENU_ACTORS_ITEMS,   UI_MENU_ACTORS_ZONAI,
                                             UI_MENU_ACTORS_OBJECTS, UI_MENU_ACTORS_OTHER};

static bool has(const char *text, const char *find) {
    for (; *text; text++) {
        size_t i = 0;
        while (find[i] && tolower((unsigned char)text[i]) == tolower((unsigned char)find[i])) i++;
        if (!find[i]) return true;
    }
    return !*find;
}

enum { COL_NAME, COL_DIST, COL_KIND, COL_LIFE, COLS };

static int compare(const ActorInfo &a, const ActorInfo &b, int col) {
    switch (col) {
    case COL_NAME: return strcmp(game_hud_actor_name(a.name), game_hud_actor_name(b.name));
    case COL_KIND: return (int)a.kind - (int)b.kind;
    case COL_LIFE: return a.hp - b.hp;
    default: return a.dist < b.dist ? -1 : a.dist > b.dist;
    }
}

static void pick(const ActorInfo &e) {
    g_pick = e, g_have_pick = true;
    memcpy(g_to, e.pos, sizeof g_to);
    game_hud_mark(&e.ref);
}

static void list_pane(void) {
    static std::vector<ActorInfo> all(8192), shown;
    actors_want(ACTORS_LIST);
    int n = actors_list(all.data(), (int)all.size());
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .62f);
    ImGui::InputTextWithHint("##actor_find", menu_text(UI_MENU_ACTORS_FIND), g_find, sizeof g_find, ImGuiInputTextFlags_EscapeClearsAll);
    g_find_active = ImGui::IsItemActive();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##actor_kind", menu_text(g_kind < 0 ? UI_MENU_ACTORS_ALL : kKinds[g_kind]))) {
        for (int k = -1; k < ACTOR_KINDS; k++)
            if (ImGui::Selectable(menu_text(k < 0 ? UI_MENU_ACTORS_ALL : kKinds[k]), k == g_kind)) g_kind = k;
        ImGui::EndCombo();
    }
    shown.clear();
    for (int i = 0; i < n; i++)
        if ((g_kind < 0 || all[i].kind == g_kind) && (has(all[i].name, g_find) || has(game_hud_actor_name(all[i].name), g_find)))
            shown.push_back(all[i]);
    char text[96];
    snprintf(text, sizeof text, menu_text(UI_MENU_ACTORS_COUNT), (int)shown.size(), n < 0 ? 0 : n);
    ImGui::TextDisabled("%s", text);
    // In a narrow window the type goes, which the filter above still picks by
    const bool narrow = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 24;
    const ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_NoSavedSettings;
    if (!ImGui::BeginTable("##actors", COLS, flags, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(menu_text(UI_MENU_ACTORS_COL_NAME), ImGuiTableColumnFlags_WidthStretch, 4);
    ImGui::TableSetupColumn(menu_text(UI_MENU_ACTORS_COL_DISTANCE), ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort, 2);
    ImGui::TableSetupColumn(menu_text(UI_MENU_ACTORS_COL_TYPE), ImGuiTableColumnFlags_WidthStretch, 2);
    ImGui::TableSetColumnEnabled(COL_KIND, !narrow);
    ImGui::TableSetupColumn(menu_text(UI_MENU_ACTORS_COL_HEALTH), ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_PreferSortDescending, 2);
    ImGui::TableHeadersRow();
    int col = COL_DIST;
    bool down = false;
    if (ImGuiTableSortSpecs *s = ImGui::TableGetSortSpecs(); s && s->SpecsCount)
        col = s->Specs[0].ColumnIndex, down = s->Specs[0].SortDirection == ImGuiSortDirection_Descending;
    std::sort(shown.begin(), shown.end(), [&](const ActorInfo &a, const ActorInfo &b) {
        int c = compare(a, b, col);
        if (c) return down ? c > 0 : c < 0;
        return a.ref.slot < b.ref.slot;
    });
    ImGuiListClipper clip;
    clip.Begin((int)shown.size());
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
            const ActorInfo &e = shown[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID((int)e.ref.slot);   // the row follows its actor when the order changes
            const bool on = g_have_pick && g_pick.ref.slot == e.ref.slot && g_pick.ref.id == e.ref.id;
            if (ImGui::Selectable(game_hud_actor_name(e.name), on, ImGuiSelectableFlags_SpanAllColumns)) pick(e);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", e.name);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::Text("%.1f m", e.dist);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(menu_text(kKinds[e.kind]));
            ImGui::TableNextColumn();
            if (e.hp_max) ImGui::Text("%d / %d", e.hp, e.hp_max);
        }
    ImGui::EndTable();
}

static void pick_pane(void) {
    if (!g_have_pick) {
        ImGui::TextWrapped("%s", menu_text(UI_MENU_ACTORS_PICK_ONE));
        return;
    }
    const bool there = actors_find(g_pick.ref, &g_pick) != 0;
    ImGui::TextColored(ImGui::GetStyle().Colors[ImGuiCol_TabSelectedOverline], "%s", game_hud_actor_name(g_pick.name));
    ImGui::TextDisabled("%s", g_pick.name);
    if (!there) {
        ImGui::TextWrapped("%s", menu_text(UI_MENU_ACTORS_GONE));
        return;
    }
    char text[160];
    snprintf(text, sizeof text, menu_text(UI_MENU_ACTORS_PLACE), g_pick.pos[0], g_pick.pos[1], g_pick.pos[2], g_pick.dist);
    ImGui::TextWrapped("%s", text);
    if (g_pick.hp_max) {
        snprintf(text, sizeof text, "%s: %d / %d", menu_text(UI_MENU_ACTORS_COL_HEALTH), g_pick.hp, g_pick.hp_max);
        ImGui::TextUnformatted(text);
    }
    if (ImGui::Button(menu_text(UI_MENU_ACTORS_LET_GO), ImVec2(-FLT_MIN, 0))) {
        g_have_pick = false;
        game_hud_mark(nullptr);
        return;
    }
    ImGui::Separator();
    if (actor_tools_is_link(g_pick.ref)) {
        ImGui::TextWrapped("%s", menu_text(UI_MENU_ACTORS_IS_LINK));
        return;
    }
    bool frozen = actor_tools_frozen(g_pick.ref) != 0, hidden = actor_tools_hidden(g_pick.ref) != 0;
    if (ImGui::Checkbox(menu_text(UI_MENU_ACTORS_FREEZE), &frozen))
        actor_tools_do(frozen ? ACTOR_DO_FREEZE : ACTOR_DO_THAW, g_pick.ref, nullptr);
    if (ImGui::Checkbox(menu_text(UI_MENU_ACTORS_HIDE), &hidden))
        actor_tools_do(hidden ? ACTOR_DO_HIDE : ACTOR_DO_SHOW, g_pick.ref, nullptr);
    if (ImGui::Button(menu_text(UI_MENU_ACTORS_DELETE), ImVec2(-FLT_MIN, 0))) actor_tools_do(ACTOR_DO_DELETE, g_pick.ref, nullptr);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", menu_text(UI_MENU_ACTORS_DELETE_NOTE));
    ImGui::Separator();
    ImGui::TextUnformatted(menu_text(UI_MENU_ACTORS_MOVE));
    static const char *const axis[3] = {"X", "Y", "Z"};
    for (int a = 0; a < 3; a++) {
        ImGui::PushID(a);
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 1.6f);
        ImGui::DragFloat(axis[a], &g_to[a], .05f, 0, 0, "%.2f");
        if (ImGui::IsItemActive()) g_find_active = true;   // a number being typed keeps the menu's own keys away as well
        ImGui::PopID();
    }
    if (ImGui::Button(menu_text(UI_MENU_ACTORS_MOVE_THERE), ImVec2(-FLT_MIN, 0))) actor_tools_do(ACTOR_DO_MOVE, g_pick.ref, g_to);
    if (ImGui::Button(menu_text(UI_MENU_ACTORS_PLACE_NOW), ImVec2(-FLT_MIN, 0))) memcpy(g_to, g_pick.pos, sizeof g_to);
    float link[3];
    if (ImGui::Button(menu_text(UI_MENU_ACTORS_TO_LINK), ImVec2(-FLT_MIN, 0)) && frame_step_player_pos(link)) {
        // two metres short of him, on the line from him to the actor, so that it does not stand in him
        float dx = g_pick.pos[0] - link[0], dz = g_pick.pos[2] - link[2], d = sqrtf(dx * dx + dz * dz);
        if (d < .1f) dx = 1, dz = 0, d = 1;
        g_to[0] = link[0] + dx / d * 2, g_to[1] = link[1] + .3f, g_to[2] = link[2] + dz / d * 2;
        actor_tools_do(ACTOR_DO_MOVE, g_pick.ref, g_to);
    }
}

static void page(void) {
    bool on = cfg_bool("TOTK_ACTOR_WATCHER") != 0;
    if (ImGui::Checkbox(menu_text(UI_MENU_ACTOR_WATCHER), &on)) {
        cfg_set("TOTK_ACTOR_WATCHER", on ? "1" : "0");
        opt_save_soon();
    }
    if (!on) {
        ImGui::TextWrapped("%s", menu_text(UI_MENU_ACTOR_WATCHER_DESC));
        return;
    }
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float share = room.x < ImGui::GetFontSize() * 36 ? .56f : .66f;   // a small window: more room for the buttons
    ImGui::BeginChild("##actor_list", ImVec2(room.x * share, room.y), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
    list_pane();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##actor_pick", ImVec2(0, room.y), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
    pick_pane();
    ImGui::EndChild();
}

void tab_actors(float scale) {
    (void)scale;
    if (!actors_supported()) {
        ImGui::TextWrapped("%s", menu_text(UI_MENU_NATIVE_UNAVAILABLE_DESC));
        return;
    }
    ImGui::BeginGroup();   // every line starts where the page does, not at the window's edge
    page();
    ImGui::EndGroup();
}
