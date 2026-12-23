// The Cheats tab's Movement group (movement.c): Link's speeds, live; every value is a multiplier of the game's own, 1 the
// game itself.
#include "imgui.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "movement.h"
#include "ui_text.h"
}

static void factor_row(const char *key, UiTextId label, UiTextId desc, float lo, float hi) {
    if (!movement_live()) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_slider(key, label, lo, hi, desc, 0.05f, "%.2f×");
}

void movement_rows(void) {
    opt_group(UI_MENU_MOVE_GROUP);
    factor_row("TOTK_SPEED_RUN", UI_MENU_MOVE_RUN, UI_MENU_MOVE_RUN_DESC, 0.25f, 5);
    factor_row("TOTK_SPEED_WALK", UI_MENU_MOVE_WALK, UI_MENU_MOVE_WALK_DESC, 0.25f, 5);
    factor_row("TOTK_SPEED_CLIMB", UI_MENU_MOVE_CLIMB, UI_MENU_MOVE_CLIMB_DESC, 0.25f, 5);
    factor_row("TOTK_SPEED_SWIM", UI_MENU_MOVE_SWIM, UI_MENU_MOVE_SWIM_DESC, 0.25f, 5);
    factor_row("TOTK_SPEED_GLIDER", UI_MENU_NATIVE_GLIDER, UI_MENU_MOVE_GLIDER_DESC, 0.25f, 10);
}
