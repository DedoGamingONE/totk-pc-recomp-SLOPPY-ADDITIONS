// The layout editor and the layouts' files (<profile>/layouts/<name>.txt, format in ui_layout.h).
//
// ui_layout.c publishes where each panel is (ui_layout_views). The editor draws a frame around them, turns the mouse's
// way into new values (ui_panel_drag) and shows them at once with ui_layout_set; nothing is written before Save.
#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <fstream>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "imgui.h"
#include "ui/layout_edit.h"
#include "ui/option_rows.h"
#include "ui_layout.h"

#ifdef _WIN32
#define strcasecmp _stricmp
#endif

extern "C" {
#include "cfg.h"
#include "ui_text.h"
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int gfx_picture_rect(float out[4]);
}

namespace fs = std::filesystem;

static const char kKey[] = "TOTK_UI_LAYOUT";
static bool g_on;
static UiPreset g_work;                  // what the editor shows
static bool g_dirty;                     // g_work differs from the file it came from
static std::vector<UiPreset> g_undo;
static char g_name[UI_LAYOUT_NAME];      // the name field
static std::string g_note;               // the last save's answer
static std::string g_sel;                // "<layout>/<pane>" of the selected panel
static int g_frames;                     // since the editor opened
static bool g_drag;
static bool g_moved;
static int g_edges;
static ImVec2 g_from;
static UiPanelView g_start;
static float g_box[4];                   // the dragged panel's box
static std::vector<std::string> g_files;
enum After { STAY, LEAVE, PICK };
static After g_after;                     // what waits for the answer to a prompt
static std::string g_next;                // PICK: the layout to change to ("": the game's own)
static const char *g_ask;                 // the prompt to open this frame
static bool g_listed;

static const char *current(void) {
    const char *v = cfg_get(kKey);
    return v ? v : "";
}

static fs::path file_of(const std::string &name) { return fs::u8path(ui_layout_dir()) / (name + ".txt"); }

static void list_files(void) {
    g_listed = true;
    g_files.clear();
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(ui_layout_dir()), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end && g_files.size() < 64; it.increment(ec)) {
        if (it->path().extension() != ".txt") continue;
        std::string n = it->path().stem().u8string();
        if (ui_preset_name_ok(n.c_str())) g_files.push_back(n);
    }
    std::sort(g_files.begin(), g_files.end(),
              [](const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
}

// The chosen layout's file into the editor; a missing or damaged one is the game's own layout, as ui_layout.c has it.
static void load_current(void) {
    memset(&g_work, 0, sizeof g_work);
    g_undo.clear();
    g_dirty = false;
    snprintf(g_name, sizeof g_name, "%s", current());
    if (!g_name[0]) return;
    std::ifstream f(file_of(g_name), std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (text.size() < UI_LAYOUT_TEXT) ui_preset_read(text.c_str(), &g_work);
}

static void choose(const char *name) {
    cfg_set(kKey, name);
    opt_save_soon();
    ui_layout_reload();
    load_current();
    g_note.clear();
}

bool layout_edit_save(const char *name) {
    char text[UI_LAYOUT_TEXT];
    if (!ui_preset_name_ok(name)) {
        g_note = menu_text(UI_MENU_LE_BAD_NAME);
        return false;
    }
    int n = ui_preset_write(&g_work, text, sizeof text);
    std::error_code ec;
    fs::path to = file_of(name), tmp = to;
    tmp += ".new";
    fs::create_directories(to.parent_path(), ec);
    bool ok = false;
    if (n > 0) {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(text, n);
        f.close();
        ok = !f.fail();
    }
    if (ok) fs::rename(tmp, to, ec);   // the old file stays whole until the new one is
    if (!ok || ec) {
        fs::remove(tmp, ec);
        g_note = menu_text(UI_MENU_LE_FAILED);
        return false;
    }
    std::string saved = name;   // name may be g_name
    choose(saved.c_str());
    list_files();
    char note[128];
    snprintf(note, sizeof note, menu_text(UI_MENU_LE_SAVED), saved.c_str());
    g_note = note;
    rt_log("ui layout: saved \"%s\", %d panels", saved.c_str(), g_work.n);
    return true;
}

void layout_edit_type(const char *name) { snprintf(g_name, sizeof g_name, "%s", name); }

int layout_edit_names(const char **vals, const char **names, int max) {
    if (!g_listed) list_files();
    vals[0] = "", names[0] = menu_text(UI_MENU_UI_LAYOUT_GAME);
    int n = 1;
    for (const std::string &f : g_files)
        if (n < max) vals[n] = names[n] = f.c_str(), n++;
    return n;
}

void layout_edit_chosen(void) {
    ui_layout_reload();
    load_current();
}

void layout_edit_start(void) {
    if (!ui_layout_available()) return;
    list_files();
    if (!g_dirty) load_current();
    g_on = true;
    g_drag = false;
    g_frames = 0;
    g_after = STAY, g_ask = nullptr;
    g_note.clear();
    ui_layout_edit(1);
}

void layout_edit_stop(void) {
    if (!g_on) return;
    g_on = g_drag = false;
    ui_layout_edit(0);
}

bool layout_edit_on(void) { return g_on; }

static std::string id_of(const UiPanelView &v) {
    return std::string(ui_layout_panels[v.panel].layout) + "/" + ui_layout_panels[v.panel].pane;
}

static void remember(void) {
    if (g_undo.size() == 64) g_undo.erase(g_undo.begin());
    g_undo.push_back(g_work);
}

static void show(void) {
    g_dirty = true;
    g_note.clear();
    ui_layout_set(&g_work);
}

static void undo(void) {
    if (g_undo.empty()) return;
    g_work = g_undo.back();
    g_undo.pop_back();
    show();
}

// The part of a panel's box that is on the picture, so the grips of one that reaches past its edge can be taken.
static float on(float v) { return std::clamp(v, 0.004f, 0.996f); }

struct Picture {   // pixels of the window <-> fractions of the game's picture
    ImVec2 at, size;
    ImVec2 to(float x, float y) const { return ImVec2(at.x + x * size.x, at.y + y * size.y); }
};

// The edges of box under the mouse, in pixels; -1: outside.
static int edges_at(const ImVec2 &a, const ImVec2 &b, const ImVec2 &m, float grip) {
    if (m.x < a.x - grip || m.x > b.x + grip || m.y < a.y - grip || m.y > b.y + grip) return -1;
    // on a small panel the grips leave the middle third for moving
    float gx = std::min(grip, (b.x - a.x) / 3), gy = std::min(grip, (b.y - a.y) / 3);
    int e = 0;
    if (m.x <= a.x + gx) e |= UI_EDGE_L;
    else if (m.x >= b.x - gx) e |= UI_EDGE_R;
    if (m.y <= a.y + gy) e |= UI_EDGE_T;
    else if (m.y >= b.y - gy) e |= UI_EDGE_B;
    return e;
}

static void panels(const Picture &pic, float scale, bool free_mouse) {
    static UiPanelView v[32];
    int n = ui_layout_views(v, 32), over = -1, over_edges = 0;
    const ImGuiIO &io = ImGui::GetIO();
    const ImVec2 m = io.MousePos;
    const float grip = 9 * scale;
    float best = FLT_MAX;
    for (int i = 0; i < n && free_mouse && !g_drag; i++) {
        int e = edges_at(pic.to(on(v[i].x0), on(v[i].y0)), pic.to(on(v[i].x1), on(v[i].y1)), m, grip);
        if (e < 0) continue;
        // the selected panel first, then the smallest: a small one on top of the item grid can still be taken
        float area = id_of(v[i]) == g_sel ? -1 : (v[i].x1 - v[i].x0) * (v[i].y1 - v[i].y0);
        if (area < best) best = area, over = i, over_edges = e;
    }
    if (free_mouse && !g_drag && ImGui::IsMouseClicked(0)) {
        g_sel = over >= 0 ? id_of(v[over]) : "";
        if (over >= 0) {
            g_drag = true, g_moved = false, g_from = m, g_edges = over_edges, g_start = v[over];
            float box[4] = {v[over].x0, v[over].y0, v[over].x1, v[over].y1};
            memcpy(g_box, box, sizeof box);
        }
    }
    if (g_drag) {
        float dx = m.x - g_from.x, dy = m.y - g_from.y;
        if (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0)) {
            if (!g_moved && dx * dx + dy * dy > 9 * scale * scale) g_moved = true, remember();   // a click only selects
            if (g_moved) {
                UiPanel p;
                ui_panel_drag(&g_start, g_edges, dx / pic.size.x, dy / pic.size.y, io.KeyShift, &p, g_box);
                if (ui_preset_put(&g_work, &p)) show();
            }
        }
        if (!ImGui::IsMouseDown(0)) g_drag = false;
    }
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const ImVec4 &c = ImGui::GetStyle().Colors[ImGuiCol_TabSelectedOverline];
    for (int i = 0; i < n; i++) {
        const bool sel = id_of(v[i]) == g_sel, lit = sel || i == over;
        ImVec2 a = pic.to(on(v[i].x0), on(v[i].y0)), b = pic.to(on(v[i].x1), on(v[i].y1));
        if (sel && g_drag && g_moved) a = pic.to(on(g_box[0]), on(g_box[1])), b = pic.to(on(g_box[2]), on(g_box[3]));
        ImU32 line = ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, lit ? 1.0f : 0.55f));
        dl->AddRect(a, b, IM_COL32(0, 0, 0, lit ? 200 : 110), 0, 0, (lit ? 4 : 3) * scale);
        dl->AddRect(a, b, line, 0, 0, (lit ? 2 : 1) * scale);
        if (!lit) continue;
        for (int k = 0; k < 9; k++) {
            if (k == 4) continue;
            ImVec2 h(a.x + (b.x - a.x) * (k % 3) / 2, a.y + (b.y - a.y) * (k / 3) / 2);
            float r = 4 * scale;
            dl->AddRectFilled(ImVec2(h.x - r, h.y - r), ImVec2(h.x + r, h.y + r), line);
            dl->AddRect(ImVec2(h.x - r, h.y - r), ImVec2(h.x + r, h.y + r), IM_COL32(0, 0, 0, 200));
        }
        const char *name = menu_text((UiTextId)ui_layout_panels[v[i].panel].text);
        const float fs = ImGui::GetFontSize() * std::clamp(io.DisplaySize.y / 1080 / scale, 0.6f, 1.0f) * 0.85f;
        ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, name);
        float pad = 4 * scale, ty = a.y - ts.y - pad * 2 - 6 * scale;
        if (ty < 0) ty = a.y + 6 * scale;
        dl->AddRectFilled(ImVec2(a.x, ty), ImVec2(a.x + ts.x + pad * 2, ty + ts.y + pad * 2), IM_COL32(0, 0, 0, 200), pad);
        dl->AddText(ImGui::GetFont(), fs, ImVec2(a.x + pad, ty + pad), IM_COL32(255, 255, 255, 255), name);
    }
}

static const UiPanelInfo *selected(void) {
    for (int i = 0; i < ui_layout_panel_count; i++)
        if (g_sel == std::string(ui_layout_panels[i].layout) + "/" + ui_layout_panels[i].pane) return &ui_layout_panels[i];
    return nullptr;
}

static void reset_selected(void) {
    const UiPanelInfo *in = selected();
    if (!in) return;
    UiPanel p = {};
    snprintf(p.layout, sizeof p.layout, "%s", in->layout);
    snprintf(p.pane, sizeof p.pane, "%s", in->pane);
    p.sx = p.sy = 1;
    remember();
    ui_preset_put(&g_work, &p);
    show();
}

// Goes on with what waited: true when the editor closes.
static bool go_on(void) {
    After a = g_after;
    g_after = STAY;
    if (a == PICK) choose(std::string(g_next).c_str());
    return a == LEAVE;
}

// Asks before unsaved changes are lost, then goes on.
static bool lose_changes(After a, const char *next) {
    g_after = a, g_next = next;
    if (!g_dirty) return go_on();
    g_ask = "##leave";
    return false;
}

// Save with the name in the field; the file of another layout is only replaced after a question.
static bool save_named(void) {
    std::error_code ec;
    if (ui_preset_name_ok(g_name) && strcasecmp(g_name, current()) && fs::exists(file_of(g_name), ec)) {
        g_ask = "##replace";
        return false;
    }
    return layout_edit_save(g_name) && go_on();
}

bool layout_edit_frame(float scale) {
    float r[4];
    const ImGuiIO &io = ImGui::GetIO();
    if (!gfx_picture_rect(r) || !(r[2] > 0) || !(r[3] > 0)) r[0] = r[1] = 0, r[2] = r[3] = 1;
    Picture pic = {ImVec2(r[0] * io.DisplaySize.x, r[1] * io.DisplaySize.y),
                   ImVec2(r[2] * io.DisplaySize.x, r[3] * io.DisplaySize.y)};
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    panels(pic, scale, !popup && !io.WantCaptureMouse);

    bool leave = false, done = false, typing = false;
    g_ask = nullptr;
    // the menu's scale has a floor for small windows on a dense display (menu_scale); here the game under it matters more
    const float small = std::clamp(io.DisplaySize.y / 1080 / scale, 0.6f, 1.0f) * 0.85f, bar = scale * small;
    ImGui::GetIO().FontGlobalScale = small;   // read by PushFont
    ImGui::PushFont(ImGui::GetFont());
    // over the item grid's lower end, which is mostly empty; its height is known from the second frame on
    ImGui::SetNextWindowPos(pic.to(0.05f, 0.92f), g_frames++ < 3 ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0, 1));
    // out of the way while a panel is on the move
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (g_drag && g_moved ? 0.15f : 1.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * bar, 8 * bar));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * bar, 6 * bar));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8 * bar, 4 * bar));
    std::string title = std::string(menu_text(UI_MENU_LE_TITLE)) + "###layout_edit";
    ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar);
    int shown = ui_layout_views(nullptr, 0);
    ImGui::SetNextItemWidth(200 * bar);
    const char *cur = current();
    if (ImGui::BeginCombo("##layout", *cur ? cur : menu_text(UI_MENU_UI_LAYOUT_GAME))) {
        const std::string was = cur;
        if (ImGui::Selectable(menu_text(UI_MENU_UI_LAYOUT_GAME), was.empty())) lose_changes(PICK, "");
        for (size_t i = 0; i < g_files.size(); i++)
            if (ImGui::Selectable(g_files[i].c_str(), g_files[i] == was) && (g_dirty || g_files[i] != was))
                lose_changes(PICK, g_files[i].c_str());
        ImGui::EndCombo();
        cur = current();   // choose may have changed it
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200 * bar);
    ImGui::InputTextWithHint("##name", menu_text(UI_MENU_LE_NAME), g_name, sizeof g_name);
    typing = ImGui::IsItemActive();
    ImGui::SameLine();
    ImGui::BeginDisabled(!g_name[0]);
    if (ImGui::Button(menu_text(UI_MENU_LE_SAVE))) save_named();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!*cur);
    if (ImGui::Button(menu_text(UI_MENU_LE_DELETE))) g_ask = "##delete";
    ImGui::EndDisabled();

    ImGui::BeginDisabled(g_undo.empty());
    if (ImGui::Button(menu_text(UI_MENU_LE_UNDO))) undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!selected());
    if (ImGui::Button(menu_text(UI_MENU_LE_RESET))) reset_selected();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!g_work.n);
    if (ImGui::Button(menu_text(UI_MENU_LE_RESET_ALL))) {
        remember();
        memset(&g_work, 0, sizeof g_work);
        show();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(menu_text(UI_MENU_LE_DONE))) done = true;
    const char *note = !g_note.empty() ? g_note.c_str()
                                       : menu_text(!shown ? UI_MENU_LE_NO_MENU : g_dirty ? UI_MENU_LE_UNSAVED : UI_MENU_LE_HINT);
    ImGui::PushTextWrapPos(560 * bar);
    ImGui::TextWrapped("%s", note);
    ImGui::PopTextWrapPos();

    if (!popup && !typing && !g_drag) {
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, true)) undo();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) done = true;
    }
    if (done) leave = lose_changes(LEAVE, "");
    if (g_ask) ImGui::OpenPopup(g_ask);
    const bool fresh = g_ask;   // the key that opened a prompt does not close it
    g_ask = nullptr;
    const ImGuiWindowFlags box = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##leave", nullptr, box)) {
        ImGui::TextUnformatted(menu_text(UI_MENU_LE_UNSAVED));
        ImGui::SetNextItemWidth(300 * scale);
        ImGui::InputTextWithHint("##name2", menu_text(UI_MENU_LE_NAME), g_name, sizeof g_name);
        bool in_name = ImGui::IsItemActive(), close = false;
        if (!g_note.empty()) ImGui::TextDisabled("%s", g_note.c_str());
        ImGui::BeginDisabled(!g_name[0]);
        if (ImGui::Button(menu_text(UI_MENU_LE_SAVE))) close = save_named(), leave = close, close |= g_ask || !g_dirty;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_MENU_LE_DISCARD))) choose(std::string(current()).c_str()), leave = go_on(), close = true;
        ImGui::SameLine();
        bool stay = ImGui::Button(menu_text(UI_MENU_LE_KEEP));
        if (!fresh && !in_name && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) stay = true;
        if (stay) g_after = STAY;
        if (close || stay) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (g_ask) ImGui::OpenPopup(g_ask);   // Save in the prompt above, under another layout's name
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##replace", nullptr, box)) {
        char ask[200];
        snprintf(ask, sizeof ask, menu_text(UI_MENU_LE_REPLACE_ASK), g_name);
        ImGui::TextUnformatted(ask);
        bool close = ImGui::Button(menu_text(UI_MENU_LE_KEEP));
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        if (!fresh && !g_ask && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) close = true;
        if (close) g_after = STAY;
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_MENU_LE_REPLACE))) {
            if (layout_edit_save(g_name)) leave = go_on();
            else g_after = STAY;
            close = true;
        }
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##delete", nullptr, box)) {
        std::string name = current();
        char ask[160];
        snprintf(ask, sizeof ask, menu_text(UI_MENU_LE_DELETE_ASK), name.c_str());
        ImGui::TextUnformatted(ask);
        bool close = ImGui::Button(menu_text(UI_MENU_LE_KEEP));
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_MENU_LE_DELETE))) {
            std::error_code ec;
            if (ui_preset_name_ok(name.c_str())) fs::remove(file_of(name), ec);
            choose("");
            list_files();
            close = true;
        }
        if (!fresh && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) close = true;
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
    ImGui::GetIO().FontGlobalScale = 1;
    ImGui::PopFont();
    return !leave;
}
