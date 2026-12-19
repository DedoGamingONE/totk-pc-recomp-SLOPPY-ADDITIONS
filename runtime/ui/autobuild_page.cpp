// Autobuild menu page (Dear ImGui): adding a shared build to the loaded save's Autobuild history from a share code or
// a .cai / .txt file, and copying a history card out as a share code or a .cai file. The work itself runs on the
// worker thread autobuild.c owns; this page asks for it and shows the answer.
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <ctime>
#include <filesystem>
#include <stdio.h>
#include <string.h>
#include <string>
#include <string_view>
#include <vector>

#include "imgui.h"
#include "ui/autobuild_page.h"
#include "ui/option_rows.h"

extern "C" {
#include "autobuild.h"
#include "cfg.h"
#include "folder_pick.h"
#include "platform/platform.h"
#include "ui_text.h"
}

namespace fs = std::filesystem;

static const char kDefaultDir[] = "./autobuild";
static std::string g_dir = kDefaultDir;
static std::vector<std::string> g_files;
static int g_file_sel = -1;
static bool g_dir_missing;
static AbEntry g_hist[AB_SLOTS];
static int g_hist_n = -1;   // -1: not read yet
static int g_hist_sel = -1;
static enum AbStatus g_seen = AB_IDLE;   // the status the history was last copied at

static bool ext_ok(const fs::path &p) {
    std::string e = p.extension().string();
    for (char &c : e) c = (char)std::tolower((unsigned char)c);
    return e == ".cai" || e == ".txt";
}

static void refresh_files(void) {
    g_files.clear();
    g_file_sel = -1;
    std::error_code ec;
    g_dir_missing = !fs::is_directory(fs::path(g_dir), ec);
    if (g_dir_missing) return;
    for (fs::directory_iterator it(fs::path(g_dir), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code sec;
        if (!it->is_regular_file(sec) || sec || !ext_ok(it->path())) continue;
        g_files.push_back(it->path().filename().string());
    }
    std::sort(g_files.begin(), g_files.end());
}

static void set_dir(const std::string &dir) {
    g_dir = dir;
    cfg_set("TOTK_AUTOBUILD_DIR", dir == kDefaultDir ? "" : dir.c_str());
    opt_save_soon();
}

// The host's folder dialog answers on its own thread; the page takes the answer when it draws.
static PlatMutex g_pick_lock = PLAT_MUTEX_INIT;
static bool g_pick_open, g_pick_ready;
static std::string g_pick_path;

static void on_picked(const char *path, void *) {
    plat_mutex_lock(&g_pick_lock);
    g_pick_ready = path != NULL;
    if (path) g_pick_path = path;
    g_pick_open = false;
    plat_mutex_unlock(&g_pick_lock);
}

// A file name for a saved card: its first part and the time, so saving twice never overwrites a file.
static std::string export_path(const AbEntry &e) {
    std::string name;
    for (const char *p = e.first; *p && name.size() < 48; p++)
        name += (std::isalnum((unsigned char)*p) || *p == '_' || *p == '-') ? *p : '_';
    if (name.empty()) name = "build";
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "-%Y%m%d-%H%M%S", &tm);
    return (fs::path(g_dir) / (name + stamp + ".cai")).string();
}

static UiTextId status_text(enum AbStatus st, bool with_file) {
    switch (st) {
    case AB_BUSY: return UI_MENU_AB_ST_BUSY;
    case AB_IMPORTED: return UI_MENU_AB_ST_IMPORTED;
    case AB_EXPORTED: return with_file ? UI_MENU_AB_ST_EXPORTED_FILE : UI_MENU_AB_ST_EXPORTED;
    case AB_LISTED: return UI_MENU_AB_ST_LISTED;
    case AB_ERR_INPUT: return UI_MENU_AB_ST_INPUT;
    case AB_ERR_PARTS: return UI_MENU_AB_ST_PARTS;
    case AB_ERR_NO_SAVE: return UI_MENU_AB_ST_NO_SAVE;
    case AB_ERR_EMPTY: return UI_MENU_AB_ST_EMPTY;
    case AB_ERR_ALL_FAVS: return UI_MENU_AB_ST_ALL_FAVS;
    case AB_ERR_NEEDS_SAVE: return UI_MENU_AB_ST_NEEDS_SAVE;
    case AB_ERR_WRITE: return UI_MENU_AB_ST_WRITE;
    default: return UI_MENU_AB_ST_IDLE;
    }
}

void tab_autobuild(float scale) {
    (void)scale;
    static bool s_inited;
    if (!s_inited) {
        const char *d = cfg_get("TOTK_AUTOBUILD_DIR");
        g_dir = d && *d ? d : kDefaultDir;
        refresh_files();
        autobuild_request_list();   // a refusal (no save yet) only shows in the status line
        s_inited = true;
    }
    plat_mutex_lock(&g_pick_lock);
    bool picking = g_pick_open;
    std::string picked;
    if (g_pick_ready) picked.swap(g_pick_path);
    g_pick_ready = false;
    plat_mutex_unlock(&g_pick_lock);
    if (!picked.empty()) {
        set_dir(picked);
        refresh_files();
    }

    char detail[256];
    enum AbStatus st = autobuild_status(detail, sizeof detail);
    const bool busy = st == AB_BUSY;
    if (st != g_seen) {   // every request that ends reads the history again (an import adds a card)
        if (st == AB_LISTED || st == AB_IMPORTED || st == AB_EXPORTED) {
            g_hist_n = autobuild_history_copy(g_hist);
            if (g_hist_sel >= g_hist_n) g_hist_sel = -1;
            if (st == AB_IMPORTED) g_hist_sel = 0;
        }
        if (st == AB_EXPORTED) refresh_files();
        g_seen = st;
    }

    const float content_h = ImGui::GetContentRegionAvail().y - opt_bottom();
    const float pair_w = ImGui::GetContentRegionAvail().x;
    const float pair_gap = 24;
    const float left_w = pair_w * opt_split() - pair_gap * 0.5f;
    const float right_w = pair_w - left_w - pair_gap;
    const ImVec4 heading_col = ImGui::GetStyle().Colors[ImGuiCol_TabSelectedOverline];
    const float full_w = -FLT_MIN;

    // ---- Left pane: adding a build ----
    ImGui::BeginChild("##ab_import", ImVec2(left_w, content_h), true, ImGuiWindowFlags_NoScrollbar);
    ImGui::TextColored(heading_col, "%s", menu_text(UI_MENU_AB_IMPORT));
    ImGui::TextWrapped("%s", menu_text(UI_MENU_AB_IMPORT_HELP));
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(menu_text(UI_MENU_AB_PASTE), ImVec2(full_w, 0))) {
        const char *clip = ImGui::GetClipboardText();
        autobuild_request_import_text(clip ? clip : "", clip ? strlen(clip) : 0);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", menu_text(UI_MENU_AB_NOTE));

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(heading_col, "%s", menu_text(UI_MENU_AB_DIR));
    ImGui::TextWrapped("%s", g_dir.c_str());
    ImGui::BeginDisabled(picking);
    if (ImGui::Button(menu_text(UI_MENU_AB_OPEN))) {
        plat_mutex_lock(&g_pick_lock);
        g_pick_open = true;
        plat_mutex_unlock(&g_pick_lock);
        folder_pick(g_dir.c_str(), on_picked, NULL);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(menu_text(UI_MENU_AB_DEFAULT_DIR))) {
        set_dir(kDefaultDir);
        refresh_files();
    }
    ImGui::SameLine();
    if (ImGui::Button(menu_text(UI_MENU_AB_REFRESH))) refresh_files();

    const float add_h = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y;
    ImGui::BeginChild("##ab_files", ImVec2(0, std::max(ImGui::GetTextLineHeightWithSpacing() * 3,
                                                       ImGui::GetContentRegionAvail().y - add_h)), true);
    if (g_dir_missing) {
        char msg[600];
        snprintf(msg, sizeof msg, menu_text(UI_MENU_AB_NO_DIR), g_dir.c_str());
        ImGui::TextWrapped("%s", msg);
    } else if (g_files.empty()) {
        ImGui::TextDisabled("%s", menu_text(UI_MENU_AB_NO_FILES));
    }
    for (int i = 0; i < (int)g_files.size(); i++) {
        if (ImGui::Selectable(g_files[i].c_str(), i == g_file_sel, ImGuiSelectableFlags_AllowDoubleClick)) {
            g_file_sel = i;
            if (ImGui::IsMouseDoubleClicked(0) && !busy)
                autobuild_request_import_file((fs::path(g_dir) / g_files[i]).string().c_str());
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(busy || g_file_sel < 0);
    if (ImGui::Button(menu_text(UI_MENU_AB_ADD_FILE), ImVec2(full_w, 0)) && g_file_sel >= 0)
        autobuild_request_import_file((fs::path(g_dir) / g_files[g_file_sel]).string().c_str());
    ImGui::EndDisabled();
    ImGui::EndChild();

    ImGui::SameLine(0, 0);
    {
        ImVec2 lp = ImGui::GetCursorScreenPos();
        ImU32 div_col = ImGui::ColorConvertFloat4ToU32(ImVec4(heading_col.x, heading_col.y, heading_col.z, 0.43f));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(lp.x + pair_gap * 0.5f, lp.y),
                                            ImVec2(lp.x + pair_gap * 0.5f, lp.y + content_h), div_col, 1.0f);
        ImGui::Dummy(ImVec2(pair_gap, content_h));
    }
    ImGui::SameLine(0, 0);

    // ---- Right pane: the history, sharing a card, and the last result ----
    ImGui::BeginChild("##ab_history", ImVec2(right_w, content_h), true);
    ImGui::TextColored(heading_col, "%s", menu_text(UI_MENU_AB_HISTORY));
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(menu_text(UI_MENU_AB_READ), ImVec2(full_w, 0))) autobuild_request_list();
    ImGui::EndDisabled();

    // under the list: the chosen card in full (three lines), the two buttons and the status (three lines)
    const float line_h = ImGui::GetTextLineHeightWithSpacing();
    const float tail_h = ImGui::GetFrameHeightWithSpacing() * 2 + line_h * 5 + ImGui::GetStyle().ItemSpacing.y * 4;
    ImGui::BeginChild("##ab_cards", ImVec2(0, std::max(line_h * 3, ImGui::GetContentRegionAvail().y - tail_h)), true);
    int shown = 0;
    for (int i = 0; i < g_hist_n; i++) {
        const AbEntry &e = g_hist[i];
        if (!e.filled) continue;
        char line[96];   // the list names the first part; the full summary shows under it for the chosen card
        snprintf(line, sizeof line, "%d. %s##ab%d", ++shown, e.first, e.entry);
        if (ImGui::Selectable(line, i == g_hist_sel)) g_hist_sel = i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", e.summary);
    }
    if (!shown) ImGui::TextWrapped("%s", menu_text(UI_MENU_AB_HISTORY_EMPTY));
    ImGui::EndChild();

    const bool card = g_hist_sel >= 0 && g_hist_sel < g_hist_n && g_hist[g_hist_sel].filled;
    ImGui::BeginChild("##ab_card", ImVec2(0, line_h * 3), false);
    if (card) {
        const AbEntry &e = g_hist[g_hist_sel];
        char parts[48];
        snprintf(parts, sizeof parts, menu_text(UI_MENU_AB_PARTS), e.parts);
        ImGui::TextWrapped("%s (%s%s%s)", e.summary, parts, e.favourite > 0 ? ", " : "",
                           e.favourite > 0 ? menu_text(UI_MENU_AB_FAVOURITE) : "");
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(busy || !card);
    if (ImGui::Button(menu_text(UI_MENU_AB_COPY), ImVec2(full_w, 0)) && card)
        autobuild_request_export(g_hist[g_hist_sel].entry, NULL);
    if (ImGui::Button(menu_text(UI_MENU_AB_SAVE), ImVec2(full_w, 0)) && card) {
        std::error_code ec;
        fs::create_directories(fs::path(g_dir), ec);   // the default folder exists only once something is saved
        autobuild_request_export(g_hist[g_hist_sel].entry, export_path(g_hist[g_hist_sel]).c_str());
    }
    ImGui::EndDisabled();

    ImGui::Separator();
    char line[600];
    snprintf(line, sizeof line, menu_text(status_text(st, detail[0] != 0)), detail);
    char status[700];
    snprintf(status, sizeof status, menu_text(UI_MENU_AMIIBO_STATUS), line);
    ImGui::TextWrapped("%s", status);
    // the detail of a refusal (a reason, a path) is English from autobuild.c, shown under the translated line
    if (st >= AB_ERR_INPUT && st != AB_ERR_PARTS && detail[0]) ImGui::TextDisabled("%s", detail);
    ImGui::EndChild();
}
