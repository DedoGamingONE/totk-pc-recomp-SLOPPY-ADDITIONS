// The free camera's locked-on character and its recorded flight in the menu, and what both show over the picture
// (freecam_more.inc does the work). menu.cpp includes this once, below menu_paths.inc.

static void rows_camera_subject(void) {
    FreecamReadout r;
    freecam_readout(&r);
    if (!r.tm.started) opt_disable_next(UI_FREECAM_NEEDED);
    if (opt_button("##cam_lock", UI_MENU_CAM_LOCK, UI_MENU_CAM_LOCK_DESC, *r.subject ? r.subject : "Link"))
        freecam_subject_toggle();
    opt_slider("TOTK_FREECAM_AIM_HEIGHT", UI_MENU_CAM_AIM_HEIGHT, -2, 5, UI_MENU_CAM_AIM_HEIGHT_DESC, 0.1f, "%+.1f m");
}

static void rows_camera_flight(void) {
    FreecamFlightInfo f;
    freecam_flight_info(&f);
    char len[48];
    snprintf(len, sizeof len, menu_text(UI_MENU_FLIGHT_STAT_LEN), f.recording ? f.at : f.seconds);
    opt_group(UI_MENU_GRP_FLIGHT);
    opt_text_row("##cam_flight_stat", menu_text(UI_MENU_FLIGHT_STAT),
                 f.recording || f.seconds > 0 ? len : menu_text(UI_MENU_FLIGHT_STAT_NONE), nullptr,
                 menu_text(UI_MENU_FLIGHT_STAT_DESC), false);
    if (freecam_state() == FREECAM_OFF) opt_disable_next(UI_FREECAM_NEEDED);
    if (opt_button("##cam_flight_rec", UI_MENU_FLIGHT_REC, UI_MENU_FLIGHT_REC_DESC,
                   f.recording ? menu_text(UI_MENU_FLIGHT_ON) : nullptr))
        freecam_flight_record(!f.recording);
    if (!(f.seconds > 0) && !f.recording) opt_disable_next(UI_FREECAM_FLIGHT_NONE);
    if (opt_button("##cam_flight_play", UI_MENU_FLIGHT_PLAY, UI_MENU_FLIGHT_PLAY_DESC,
                   f.playing ? menu_text(UI_MENU_FLIGHT_PLAYING) : nullptr))
        freecam_flight_play(!f.playing);
    opt_slider("TOTK_FREECAM_FLIGHT_SMOOTH", UI_MENU_CAM_FLIGHT_SMOOTH, 0, 2, UI_MENU_CAM_FLIGHT_SMOOTH_DESC, 0.1f, "%.1f s");
}

// ---- over the picture, behind the open menu and never in a photo: the readout (TOTK_FREECAM_READOUT) at the lower
// left, and a red dot with the time while a flight is recorded. Nothing shows while a path or a flight plays, so a
// screen recording of it is clean.
static bool flight_overlay_live(void) {
    if (freecam_state() == FREECAM_OFF || screenshot_taking()) return false;
    FreecamFlightInfo f;
    freecam_flight_info(&f);
    if (f.recording) return true;
    return cfg_bool("TOTK_FREECAM_READOUT") && !f.playing && !freecam_path_playing();
}

static void flight_overlay_draw(const MenuTarget *t, float scale) {
    if (!flight_overlay_live()) return;
    float r[4] = {0, 0, 1, 1};
    gfx_picture_rect(r);
    const ImVec2 o(r[0] * t->width, r[1] * t->height);
    const float h = r[3] * t->height, pad = 10 * scale, line = ImGui::GetTextLineHeight() * 1.15f;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    FreecamFlightInfo f;
    freecam_flight_info(&f);
    if (f.recording) {
        char at[32];
        snprintf(at, sizeof at, "%d:%04.1f", (int)f.at / 60, f.at - (int)f.at / 60 * 60);
        const ImVec2 sz = ImGui::CalcTextSize(at), p(o.x + 28 * scale, o.y + 28 * scale);
        dl->AddRectFilled(p, ImVec2(p.x + 3 * pad + 12 * scale + sz.x, p.y + 2 * pad + sz.y), IM_COL32(0, 0, 0, 150), 6 * scale);
        dl->AddCircleFilled(ImVec2(p.x + pad + 6 * scale, p.y + pad + 0.5f * sz.y), 6 * scale, IM_COL32(235, 60, 50, 255));
        dl->AddText(ImVec2(p.x + 2 * pad + 12 * scale, p.y + pad), IM_COL32(255, 255, 255, 240), at);
    }
    if (!cfg_bool("TOTK_FREECAM_READOUT") || f.playing || freecam_path_playing()) return;
    FreecamReadout info;
    freecam_readout(&info);
    if (!info.tm.started) return;
    char text[5][128];
    int n = 0;
    snprintf(text[n++], sizeof text[0], menu_text(UI_READOUT_SPEED), (double)info.tm.speed);
    snprintf(text[n++], sizeof text[0], menu_text(UI_READOUT_FOV), (double)info.tm.fov_deg);
    snprintf(text[n++], sizeof text[0], menu_text(UI_READOUT_TILT), (double)info.tm.roll_deg);
    snprintf(text[n++], sizeof text[0], menu_text(UI_READOUT_HEIGHT), info.tm.pos[1] - 105.5);   // as on the minimap
    if (info.has_subject && *info.subject) snprintf(text[n++], sizeof text[0], "%s %.1f m", info.subject, info.distance);
    else if (info.has_subject) snprintf(text[n++], sizeof text[0], menu_text(UI_READOUT_LINK), info.distance);
    float wide = 0;
    for (int i = 0; i < n; i++) wide = ImMax(wide, ImGui::CalcTextSize(text[i]).x);
    const ImVec2 p(o.x + 28 * scale, o.y + h - 28 * scale - 2 * pad - n * line);
    dl->AddRectFilled(p, ImVec2(p.x + 2 * pad + wide, p.y + 2 * pad + n * line), IM_COL32(0, 0, 0, 140), 6 * scale);
    for (int i = 0; i < n; i++)
        dl->AddText(ImVec2(p.x + pad, p.y + pad + i * line), IM_COL32(255, 255, 255, 235), text[i]);
}
