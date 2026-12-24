// What online co-op draws over the game: names over the other players, their labels on the map, the panel with how they are,
// the travel effect, messages and the emote wheel. ui/menu.cpp asks once a frame whether there is anything (_begin) and lets
// it draw when so (_draw), on the thread that shows the frames.
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "ui/menu.h"

extern "C" {
#include "cfg.h"
#include "coop_chat.h"
#include "coop_player.h"
#include "coop_core.h"
#include "coop_death.h"
// of host.h and coop_game.h, which only C can include
int gfx_world_to_screen(const float world[3], float out[2], float *dist);
void coop_view_hidden(const float (*world)[3], int n, uint8_t *hidden);
int coop_view_way(const float world[3], float out[2]);
}

namespace {

constexpr float kTurn = 6.2831853f;
constexpr ImU32 kGreen = IM_COL32(94, 226, 164, 255), kYellow = IM_COL32(255, 215, 95, 255), kRed = IM_COL32(255, 96, 96, 255),
                kGrey = IM_COL32(190, 190, 190, 255);

struct Frame {   // what _begin found, for _draw
    CoopTag player[COOP_PLAYERS];
    CoopMapLabel label[2 * COOP_PLAYERS];
    CoopChat chat;
    CoopNet net;
    int players, labels, travelling;
    float feet[3], travel_s;
    bool net_trouble;
} now;

struct Paper {   // the window, in pixels
    ImDrawList *list;
    ImFont *font;
    float w, h, scale;

    bool find(float x, float y, float z, ImVec2 *at, float margin = FLT_MAX) const {   // a place of the world
        float world[3] = {x, y, z}, part[2];
        if (!gfx_world_to_screen(world, part, nullptr)) return false;
        if (fabsf(part[0] - .5f) > .5f + margin || fabsf(part[1] - .5f) > .5f + margin) return false;
        *at = ImVec2(part[0] * w, part[1] * h);
        return true;
    }
    ImVec2 size(float px, const char *text) const { return font->CalcTextSizeA(px, FLT_MAX, 0, text); }
};

struct Box { ImVec2 a, b; };

// Text on a dark plate with (x, y) in the middle of its lower edge; edge 0: no border.
Box plate_at(const Paper &p, float px, float x, float y, const char *text) {
    ImVec2 s = p.size(px, text);
    float side = 6 * p.scale, rim = 2 * p.scale;
    return {ImVec2(x - s.x / 2 - side, y - s.y - rim), ImVec2(x + s.x / 2 + side, y + rim)};
}
void plate(const Paper &p, float px, const Box &box, const char *text, ImU32 ink, ImU32 ground, ImU32 edge) {
    p.list->AddRectFilled(box.a, box.b, ground, 4 * p.scale);
    if (edge) p.list->AddRect(box.a, box.b, edge, 4 * p.scale, 0, 1.2f * p.scale);
    p.list->AddText(p.font, px, ImVec2(box.a.x + 6 * p.scale, box.a.y + 2 * p.scale), ink, text);
}

template <size_t N> void add(char (&line)[N], const char *format, ...) {   // to the end of line, cut off where it is full
    size_t n = strlen(line);
    va_list args;
    va_start(args, format);
    vsnprintf(line + n, N - n, format, args);
    va_end(args);
}

// The sign of a shrine: a diamond with an arched door, in the player's colour. r: from the middle to a corner.
void shrine_sign(const Paper &p, ImVec2 at, float r, ImU32 color) {
    auto diamond = [&](float far, ImU32 fill) {
        p.list->AddQuadFilled(ImVec2(at.x, at.y - far), ImVec2(at.x + far, at.y), ImVec2(at.x, at.y + far), ImVec2(at.x - far, at.y), fill);
    };
    constexpr ImU32 kDark = IM_COL32(12, 14, 18, 255);
    diamond(r * 1.22f, kDark), diamond(r, color), diamond(r * .76f, kDark);
    float wide = r * .27f, top = at.y - r * .1f, low = at.y + r * .36f;
    p.list->AddCircleFilled(ImVec2(at.x, top), wide, color, 20);
    p.list->AddRectFilled(ImVec2(at.x - wide, top), ImVec2(at.x + wide, low), color);
}

ImU32 with_alpha(ImU32 color, float alpha) { return (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, (int)(255 * alpha)); }
ImU32 color_of(const CoopTag &t) { return t.color ? t.color : IM_COL32_WHITE; }

// Somebody travels: a beam of light with rings that widen as they climb and sparks round it, a good two seconds long.
void travel_effect(const Paper &p, const float feet[3], float s) {
    constexpr float kLength = 2.2f, kIn = .18f, kOut = .6f;
    float light = fminf(fminf(s / kIn, (kLength - s) / kOut), 1);
    ImVec2 low, high;
    if (!(light > 0) || !p.find(feet[0], feet[1] + .02f, feet[2], &low, .25f) || !p.find(feet[0], feet[1] + 2.4f, feet[2], &high)) return;
    auto shade = [&](int r, int g, int b, float strength) { return IM_COL32(r, g, b, (int)(255 * strength * light)); };
    float half = (17.5f + 2.5f * sinf(s * 34)) * p.scale;
    p.list->AddQuadFilled(ImVec2(low.x - half, low.y), ImVec2(high.x - .65f * half, high.y), ImVec2(high.x + .65f * half, high.y),
                          ImVec2(low.x + half, low.y), shade(80, 180, 255, .24f));
    p.list->AddLine(low, high, shade(170, 235, 255, .82f), 3.5f * p.scale);
    p.list->AddLine(low, high, shade(255, 255, 255, .59f), 1.2f * p.scale);

    constexpr int kRings = 3, kCorners = 24, kSparks = 14;
    float whole;
    for (int ring = 0; ring < kRings; ring++) {
        float age = modff(s / .9f + (float)ring / kRings, &whole), wide = .28f + .72f * age, up = feet[1] + .05f + .55f * age * age;
        ImVec2 corner[kCorners];
        int n = 0;
        while (n < kCorners && p.find(feet[0] + cosf(n * kTurn / kCorners) * wide, up, feet[2] + sinf(n * kTurn / kCorners) * wide, &corner[n])) n++;
        if (n == kCorners) p.list->AddPolyline(corner, n, shade(150, 225, 255, .7f * (1 - age)), ImDrawFlags_Closed, 2 * p.scale);
    }
    for (int spark = 0; spark < kSparks; spark++) {   // each at its own height, turned by the golden angle from the last
        float age = modff(s * .9f + spark * .137f, &whole), angle = spark * 2.4f + s * 2, out = .2f + .5f * modff(spark * .618f, &whole);
        ImVec2 at;
        if (p.find(feet[0] + cosf(angle) * out, feet[1] + .1f + 2.3f * age, feet[2] + sinf(angle) * out, &at))
            p.list->AddCircleFilled(at, (1.5f + 2 * sinf(age * kTurn / 2)) * p.scale, shade(210, 245, 255, .78f * (1 - age)));
    }
}

// The names over the players' heads with how far they are, faint behind the scenery. The nearest is drawn last, and one that
// would cover a nearer one's name moves up above it.
void names(const Paper &p) {
    float px = ImGui::GetFontSize() * .8f, chest[COOP_PLAYERS][3];
    uint8_t hidden[COOP_PLAYERS] = {};
    int order[COOP_PLAYERS], n = 0;
    for (int i = 0; i < now.players; i++) {
        const CoopTag &t = now.player[i];
        chest[i][0] = t.feet[0], chest[i][1] = t.feet[1] + 1.6f, chest[i][2] = t.feet[2];
        if (!t.same_map) continue;   // in a shrine: that place is another map's
        int k = n++;
        for (; k && now.player[order[k - 1]].dist > t.dist; k--) order[k] = order[k - 1];
        order[k] = i;
    }
    coop_view_hidden(chest, now.players, hidden);
    struct { Box box; char text[96]; const CoopTag *of; float alpha; } sign[COOP_PLAYERS];
    int signs = 0;
    for (int k = 0; k < n; k++) {
        const CoopTag &t = now.player[order[k]];
        ImVec2 at;
        if (!p.find(t.feet[0], t.feet[1] + 2.05f, t.feet[2], &at, 0)) continue;
        auto &s = sign[signs];
        snprintf(s.text, sizeof s.text, "%s", t.name);
        if (t.dist >= 1000) add(s.text, "  %.1f km", t.dist / 1000);
        else if (t.dist >= 0) add(s.text, "  %.0f m", t.dist);
        if (coop_speaking(t.id)) add(s.text, "  [Talking]");
        if (t.teleport) add(s.text, "  [Teleporting]");
        if (t.emote) add(s.text, "  [%s]", coop_emote_name(t.emote));
        s.of = &t, s.alpha = hidden[order[k]] ? .35f : 1;
        s.box = plate_at(p, px, at.x, at.y, s.text);
        for (int i = 0; i < signs; i++) {   // the nearer ones, lowest first where they already moved
            const Box &o = sign[i].box;
            if (s.box.a.x >= o.b.x || s.box.b.x <= o.a.x || s.box.a.y >= o.b.y || s.box.b.y <= o.a.y) continue;
            float up = s.box.b.y - o.a.y + 2 * p.scale;
            s.box.a.y -= up, s.box.b.y -= up;
            i = -1;   // it may cover another one there; each turn moves it further up, so this ends
        }
        signs++;
    }
    while (signs--)
        plate(p, px, sign[signs].box, sign[signs].text, with_alpha(color_of(*sign[signs].of), .92f * sign[signs].alpha),
              IM_COL32(0, 0, 0, (int)(150 * sign[signs].alpha)), 0);
}

bool talking() { return coop_rescue_seconds() || now.chat.count || now.chat.mic || now.chat.to[0]; }

// Players out of view: a small arrow near the edge of the window that points to them, with the name and how far.
void ways(const Paper &p) {
    constexpr float kNear = 8;   // metres: that close nobody has to be looked for
    float px = ImGui::GetFontSize() * .7f, size = 9 * p.scale;
    float side = p.w / 2 - 90 * p.scale, tall = p.h / 2 - 90 * p.scale;
    for (int i = 0; i < now.players; i++) {
        const CoopTag &t = now.player[i];
        float place[3] = {t.feet[0], t.feet[1] + 1.2f, t.feet[2]}, way[2];
        ImVec2 seen;
        if (!t.same_map || t.stale || t.dist < kNear || side <= 0 || tall <= 0) continue;
        if (p.find(place[0], place[1], place[2], &seen, 0) || !coop_view_way(place, way)) continue;
        float x = way[0] * p.w, y = way[1] * p.h, length = hypotf(x, y);
        if (!(length > 0)) x = 0, y = length = 1;   // right behind: down
        x /= length, y /= length;
        float out = fminf(x ? side / fabsf(x) : FLT_MAX, y ? tall / fabsf(y) : FLT_MAX);
        ImVec2 at(p.w / 2 + x * out, p.h / 2 + y * out);
        // beside the messages, not under them
        if (talking() && at.x < p.w * .38f && at.y > p.h * .35f && at.y < p.h * .72f) at.x = p.w * .38f + 4 * size;
        auto corner = [&](float ahead, float aside) { return ImVec2(at.x + (x * ahead - y * aside) * size, at.y + (y * ahead + x * aside) * size); };
        p.list->AddTriangleFilled(corner(1.8f, 0), corner(-.8f, 1.2f), corner(-.8f, -1.2f), with_alpha(color_of(t), .85f));
        p.list->AddTriangle(corner(1.8f, 0), corner(-.8f, 1.2f), corner(-.8f, -1.2f), IM_COL32(0, 0, 0, 170), 1.5f * p.scale);
        char text[48];
        snprintf(text, sizeof text, "%s", t.name);
        add(text, t.dist >= 1000 ? "  %.1f km" : "  %.0f m", t.dist >= 1000 ? t.dist / 1000 : t.dist);
        plate(p, px, plate_at(p, px, at.x, at.y - 2.2f * size, text), text, with_alpha(color_of(t), .85f), IM_COL32(0, 0, 0, 120), 0);
    }
}

// The players' names on the full map. The labels come in the units of the game's own layouts, 1080 to the height of the
// window, from its middle and upwards; a wider window only shows more to the sides. A name that would cover another one moves up.
void map_labels(const Paper &p) {
    Box taken[2 * COOP_PLAYERS];
    int n = 0;
    float unit = p.h / 1080, px = ImGui::GetFontSize() * .78f;
    for (int i = 0; i < now.labels; i++) {
        const CoopMapLabel &l = now.label[i];
        ImVec2 at(p.w / 2 + l.dx_ui * unit, p.h / 2 - l.dy_ui * unit);
        if (at.x < 0 || at.x > p.w || at.y < 0 || at.y > p.h) continue;
        if (l.marker) {
            p.list->AddCircleFilled(at, 6 * p.scale, l.color);
            p.list->AddCircle(at, 10 * p.scale, l.color, 0, 2 * p.scale);
        }
        ImU32 ink = l.color ? l.color : IM_COL32(255, 255, 255, 245);
        if (l.shrine) shrine_sign(p, at, 17 * unit, with_alpha(l.rgba, 1));
        Box box = plate_at(p, px, at.x, at.y - (l.shrine ? 25 : 16) * unit, l.name);
        for (int k = 0; k < n; k++) {
            const Box &o = taken[k];
            if (box.a.x >= o.b.x || box.b.x <= o.a.x || box.a.y >= o.b.y || box.b.y <= o.a.y) continue;
            float up = box.b.y - o.a.y + 2 * p.scale;
            box.a.y -= up, box.b.y -= up;
            k = -1;   // each turn moves it further up, so this ends
        }
        taken[n++] = box;
        plate(p, px, box, l.name, ink, IM_COL32(12, 14, 18, 195), with_alpha(l.rgba, .69f));
    }
}

// ---- the panel: one row a player, this game's own first

struct Signal { char text[40]; ImU32 color; };   // how a connection is; empty: not to be said
Signal signal_of(const CoopNet &net) {
    Signal s = {"", kGrey};
    const char *trouble = coop_netstat_problem(&net), *mode = cfg_value("TOTK_COOP_PING_HUD");
    if (!mode) mode = "";
    if (!net.known || !strcmp(mode, "off") || (!strcmp(mode, "problems") && !*trouble)) return s;
    if (net.host) snprintf(s.text, sizeof s.text, "Host");
    else if (net.stalled) snprintf(s.text, sizeof s.text, "%s", trouble);
    else snprintf(s.text, sizeof s.text, "%d ms%s%s", net.rtt, *trouble ? "  " : "", trouble);
    int grade = coop_netstat_grade(&net);
    s.color = grade == COOP_NET_GOOD ? kGreen : grade == COOP_NET_FAIR ? kYellow : grade == COOP_NET_BAD ? kRed : kGrey;
    return s;
}

struct Rows {
    const Paper &p;
    float px, y;
    void row(const char *text, ImU32 ink, const Signal &signal, const CoopTag *life = nullptr, bool shrine = false) {
        float x = 16 * p.scale, side = 10 * p.scale, tall = px + 12 * p.scale, sign = shrine ? px * 1.15f : 0, words = sign + p.size(px, text).x;
        float gap = *signal.text ? side : 0, right = x + side + words + gap + p.size(px, signal.text).x + side;
        p.list->AddRectFilled(ImVec2(x, y), ImVec2(right, y + tall), IM_COL32(10, 16, 24, 195), 5 * p.scale);
        if (shrine) shrine_sign(p, ImVec2(x + side + px * .4f, y + 4 * p.scale + px * .5f), px * .42f, ink);
        p.list->AddText(p.font, px, ImVec2(x + side + sign, y + 4 * p.scale), ink, text);
        if (gap > 0) p.list->AddText(p.font, px, ImVec2(x + side + words + gap, y + 4 * p.scale), signal.color, signal.text);
        if (life) {   // hearts beyond the most there are (a meal's) show as a full yellow bar
            float part = fminf((float)life->life / life->maximum, 1), from = x + 8 * p.scale, to = right - 8 * p.scale;
            float top = y + tall - 5 * p.scale, end = y + tall - 2 * p.scale;
            ImU32 color = life->life > life->maximum ? kYellow : part <= .25f ? kRed : kGreen;
            p.list->AddRectFilled(ImVec2(from, top), ImVec2(to, end), IM_COL32(90, 95, 100, 255));
            if (part > 0) p.list->AddRectFilled(ImVec2(from, top), ImVec2(from + (to - from) * part, end), color);
        }
        y += tall + 5 * p.scale;
    }
};

bool in_shrine(int place) { return (place & 255) == COOP_PLACE_SHRINE; }

const char *state_of(const CoopTag &t) {
    if (t.stale) return t.place == COOP_PLACE_LOADING ? "" : "  Waiting...";
    return t.down ? "  Down - stand near" : t.dying ? "  Respawning" : coop_speaking(t.id) ? "  Talking" : "";
}

float panel_end, messages_end;   // of this frame, from the top: the messages stay clear of the players, the typed line of both

void panel(const Paper &p, bool everything) {   // everything: also health, distance and what they do, not the connections alone
    Rows rows = {p, ImGui::GetFontSize() * .72f, p.h * .32f};
    Signal own = signal_of(now.net);
    const char *place = coop_place_text(coop_place(coop_self()));
    if (*own.text || (everything && now.players && *place)) {
        char text[40] = "You";
        if (*place) add(text, "  %s", place);
        const ImU32 team = coop_team_color(coop_player_team(coop_self()));
        rows.row(text, team ? team : IM_COL32_WHITE, own, nullptr, in_shrine(coop_place(coop_self())));
    }
    for (int i = 0; i < now.players; i++) {
        const CoopTag &t = now.player[i];
        Signal signal = t.stale ? Signal{"", kGrey} : signal_of(t.net);
        if (!everything) {
            if (*signal.text) rows.row(t.name, color_of(t), signal);
            continue;
        }
        char text[128];
        snprintf(text, sizeof text, "%s", t.name);
        bool life = !t.stale && t.life >= 0;
        if (life && t.maximum) add(text, "  %g/%g HP", t.life / 4.f, t.maximum / 4.f);
        else if (life) add(text, "  %g HP", t.life / 4.f);
        place = coop_place_text(t.place);
        if (*place) add(text, "  %s", place);
        else if (!t.stale && t.dist >= 0) add(text, "  %.0f m", t.dist);
        add(text, "%s", state_of(t));
        rows.row(text, t.stale ? kGrey : color_of(t), signal, life && t.maximum > 0 ? &t : nullptr, in_shrine(t.place));
    }
    panel_end = rows.y;
}

constexpr float kChatText = .72f;   // of the menu's letters

void messages(const Paper &p) {
    static float tall;   // the last frame's
    messages_end = fmaxf(p.h * .7f, panel_end);
    int down = coop_rescue_seconds();
    const CoopChat &chat = now.chat;
    if (!talking()) return;
    messages_end = fmaxf(p.h * .7f, panel_end + tall);
    ImGui::SetNextWindowPos(ImVec2(16 * p.scale, messages_end), ImGuiCond_Always, ImVec2(0, 1));   // grows upwards, and down when the players are in the way
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * p.scale, 8 * p.scale));
    ImGui::SetNextWindowSize(ImVec2(p.w * .36f, 0));
    ImGui::SetNextWindowBgAlpha(.78f);
    if (ImGui::Begin("##coop_messages", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::SetWindowFontScale(kChatText);
        for (int i = 0; i < chat.count; i++) ImGui::TextWrapped("%s", chat.text[i]);
        if (chat.to[0]) ImGui::TextColored(ImVec4(.58f, .86f, 1, 1), "%s", chat.to);
        if (down) ImGui::TextWrapped("Down for up to %d s. A teammate can revive you within 3 m.", down);
        if (chat.mic) ImGui::TextUnformatted(chat.mic < 0 ? "Microphone unavailable" : chat.mic == 2 ? "Listening for voice" : "Transmitting");
        tall = ImGui::GetWindowHeight();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// The line a message is typed in over the game, under the messages. Enter sends it, Esc leaves; the game gets no input.
void typing_line(const Paper &p) {
    static char text[128];
    static bool open;
    if (!now.chat.typing || menu_is_open()) { open = false; return; }
    ImGui::SetNextWindowPos(ImVec2(16 * p.scale, messages_end + 6 * p.scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * p.scale, 8 * p.scale));
    ImGui::SetNextWindowSize(ImVec2(p.w * .36f, 0));
    ImGui::SetNextWindowBgAlpha(.9f);
    if (!open) ImGui::SetNextWindowFocus();
    if (ImGui::Begin("##coop_typing", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav)) {
        ImGui::SetWindowFontScale(kChatText);
        if (!open) text[0] = 0, open = true;
        if (!ImGui::IsAnyItemActive()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        bool send = ImGui::InputTextWithHint("##line", "Message - Enter sends, Esc leaves", text, sizeof text, ImGuiInputTextFlags_EnterReturnsTrue);
        if (send) coop_chat_send(text);
        if (send || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) coop_chat_close();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// The ready-made messages, in the place of the typed line: up and down choose, A sends, B leaves (coop_chat.c).
void quick_list(const Paper &p) {
    if (!now.chat.quick || menu_is_open()) return;
    ImGui::SetNextWindowPos(ImVec2(p.w / 2, p.h * .5f), ImGuiCond_Always, ImVec2(.5f, .5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * p.scale, 12 * p.scale));
    ImGui::SetNextWindowBgAlpha(.88f);
    if (ImGui::Begin("##coop_quick", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::SetWindowFontScale(.85f);
        ImGui::TextColored(ImVec4(.58f, .86f, 1, 1), "%s", now.chat.to);
        for (int i = 0; i < QUICK_MESSAGES; i++) ImGui::Selectable(coop_quick_message[i], i + 1 == now.chat.quick);
        ImGui::SetWindowFontScale(.62f);
        ImGui::TextDisabled("A sends    B leaves");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void emote_wheel(Paper p) {
    p.list = ImGui::GetForegroundDrawList();
    constexpr int kEmotes = 5;
    float px = ImGui::GetFontSize() * .78f, far = 112 * p.scale;
    ImVec2 middle(p.w / 2, p.h * .56f);
    auto word = [&](ImVec2 at, const char *text, bool on_plate) {
        ImVec2 s = p.size(px, text), corner(at.x - s.x / 2, at.y - s.y / 2), rim(8 * p.scale, 4 * p.scale);
        if (on_plate)
            p.list->AddRectFilled(ImVec2(corner.x - rim.x, corner.y - rim.y), ImVec2(corner.x + s.x + rim.x, corner.y + s.y + rim.y),
                                  IM_COL32(28, 36, 48, 235), 5 * p.scale);
        p.list->AddText(p.font, px, corner, on_plate ? IM_COL32(255, 255, 255, 245) : IM_COL32(225, 232, 240, 220), text);
    };
    p.list->AddCircleFilled(middle, far + 26 * p.scale, IM_COL32(10, 14, 20, 205), 48);
    p.list->AddCircle(middle, far + 26 * p.scale, IM_COL32(255, 255, 255, 120), 48, 2 * p.scale);
    for (int i = 0; i < kEmotes; i++) {   // the first at the top, then clockwise
        char text[32];
        snprintf(text, sizeof text, "%d  %s", i + 1, coop_emote_name(i + 1));
        word(ImVec2(middle.x + sinf(i * kTurn / kEmotes) * far, middle.y - cosf(i * kTurn / kEmotes) * far), text, true);
    }
    word(middle, "Emote wheel  -  press 1-5", false);
}

// Test switch TOTK_COOP_SHOT=<folder>: pictures of the window with what is drawn here, which the game's own ones lack.
void test_picture(const char **shot) {
    static int frames[2];
    static char path[512];
    const char *folder = cfg_get("TOTK_COOP_SHOT");
    if (!folder || !*folder || (!now.labels && !now.players)) return;
    bool map = now.labels > 0;
    int n = ++frames[map], every = map ? 120 : 600;
    if (n % every != every / 2) return;
    snprintf(path, sizeof path, "%s/%s-%d.png", folder, map ? "map" : "tags", n);
    *shot = path;
}

}   // namespace

extern "C" int coop_menu_overlay_begin(void) {
    now.players = coop_player_tags(now.player, COOP_PLAYERS);
    now.labels = coop_map_labels(now.label, 2 * COOP_PLAYERS);
    now.travelling = coop_teleport_fx(now.feet, &now.travel_s);
    now.net = coop_net_own();
    now.net_trouble = coop_netstat_grade(&now.net) >= COOP_NET_FAIR;   // with nobody about, only this is worth a panel
    int talk = coop_chat_frame(&now.chat);
    return talk || now.players || now.labels || now.travelling || now.net_trouble;
}

extern "C" void coop_menu_overlay_draw(uint32_t width, uint32_t height, float scale, const char **shot) {
    Paper p = {ImGui::GetBackgroundDrawList(), ImGui::GetFont(), (float)width, (float)height, scale};   // under the menu's windows
    if (now.travelling) travel_effect(p, now.feet, now.travel_s);
    for (int i = 0; i < now.players; i++)
        if (now.player[i].teleport && now.player[i].same_map) travel_effect(p, now.player[i].feet, now.player[i].teleport_t);
    panel_end = 0;
    if (now.labels) map_labels(p);
    else if (!coop_death_screen()) {   // nothing over the words Game Over
        if (now.players && !menu_is_open() && cfg_bool("TOTK_COOP_ARROWS")) ways(p);
        if (now.players) names(p);
        if (!menu_is_open() && (now.players || now.net_trouble)) panel(p, cfg_bool("TOTK_COOP_PARTY_HUD"));
    }
    messages(p);
    typing_line(p);
    quick_list(p);
    if (coop_emote_wheel_active()) emote_wheel(p);
    test_picture(shot);
}
