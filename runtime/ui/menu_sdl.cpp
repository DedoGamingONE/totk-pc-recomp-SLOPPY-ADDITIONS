// SDL3 adapter of the in-game menu: the window's events to menu events (menu.h), as ui/menu_win.cpp does for Win32.
// Window thread (gfx_window_sdl.c's event loop, after input_sdl_event).
//
// F1 opens and closes the menu, Esc opens it (with the menu open, Esc goes to the menu, which closes). Esc also releases
// the cursor (input_sdl.c sees the event first; closing the menu gives the capture back). While the menu is open, its
// keys, the mouse and focus changes go to it; the game reads the keyboard through input_sdl.c and gets nothing while
// the menu is open (input_menu). Mouse positions come in window units and go to the menu in pixels.
#include <SDL3/SDL.h>

#include "imgui.h"

extern "C" {
#include "input.h"
#include "input_sdl.h"
#include "ui/menu.h"
}

static ImGuiKey key_of(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
    case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
    case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
    case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return ImGuiKey_Enter;
    case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
    case SDL_SCANCODE_ESCAPE: return ImGuiKey_Escape;
    case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
    case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
    case SDL_SCANCODE_DELETE: return ImGuiKey_Delete;   // clears a cell of the remapping rows
    case SDL_SCANCODE_HOME: return ImGuiKey_Home;
    case SDL_SCANCODE_END: return ImGuiKey_End;
    case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
    case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return ImGuiKey_LeftShift;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return ImGuiKey_LeftCtrl;
    case SDL_SCANCODE_Q: return ImGuiKey_Q;   // previous tab
    case SDL_SCANCODE_E: return ImGuiKey_E;   // next tab
    // the rest of what a typed entry takes (option_rows.cpp entry_char): a decimal point, a minus and the x of a size
    case SDL_SCANCODE_PERIOD: return ImGuiKey_Period;
    case SDL_SCANCODE_KP_PERIOD: return ImGuiKey_KeypadDecimal;
    case SDL_SCANCODE_MINUS: return ImGuiKey_Minus;
    case SDL_SCANCODE_KP_MINUS: return ImGuiKey_KeypadSubtract;
    case SDL_SCANCODE_X: return ImGuiKey_X;
    case SDL_SCANCODE_F: return ImGuiKey_F;   // Ctrl+F: the search field
    case SDL_SCANCODE_KP_MULTIPLY: return ImGuiKey_KeypadMultiply;
    default: break;
    }
    // the letters and the apostrophe, for a row that takes words (the armor sets' names, option_rows.cpp
    // poll_typed_char); without them only the few letters above reached the menu
    if (sc == SDL_SCANCODE_APOSTROPHE) return ImGuiKey_Apostrophe;
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return (ImGuiKey)(ImGuiKey_A + (sc - SDL_SCANCODE_A));
    // the digits, for a typed entry (option_rows.cpp entry_char); SDL orders 1..9 before 0
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return (ImGuiKey)(ImGuiKey_1 + (sc - SDL_SCANCODE_1));
    if (sc == SDL_SCANCODE_0) return ImGuiKey_0;
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) return (ImGuiKey)(ImGuiKey_Keypad1 + (sc - SDL_SCANCODE_KP_1));
    if (sc == SDL_SCANCODE_KP_0) return ImGuiKey_Keypad0;
    return ImGuiKey_None;
}

// SDL sends typed text only between SDL_StartTextInput and SDL_StopTextInput: on while the menu is open, for its
// search field. Checked before and after every event, so the first key after F1 is not lost.
static void text_input_sync(void) {
    static bool on;
    bool want = menu_takes_text() != 0;
    SDL_Window *w = gfx_window_sdl();
    if (want == on || !w) return;
    if (want) SDL_StartTextInput(w);
    else SDL_StopTextInput(w);
    on = want;
}

static void menu_sdl_event_one(const SDL_Event *e);

extern "C" void menu_sdl_event(const SDL_Event *e) {
    text_input_sync();
    menu_sdl_event_one(e);
    text_input_sync();
}

static void menu_sdl_event_one(const SDL_Event *e) {
    float d = (float)gfx_window_sdl_density();
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        // Esc with the menu open (opened by F1 too) is not a toggle here: it goes to the menu, which closes itself
        if (!e->key.repeat && (e->key.scancode == SDL_SCANCODE_F1 ||
                               (e->key.scancode == SDL_SCANCODE_ESCAPE && !menu_takes_text()))) {
            menu_toggle();
            return;
        }
        if (e->key.scancode == SDL_SCANCODE_F10) {
            if (!e->key.repeat) {
                if (e->key.mod & SDL_KMOD_ALT) menu_prof_export_csv();
                else if (e->key.mod & SDL_KMOD_CTRL) menu_prof_pin_baseline();
                else if (e->key.mod & SDL_KMOD_SHIFT) menu_prof_cycle_view();
                else menu_perf_cycle();
            }
            return;
        }
        if (e->key.scancode == SDL_SCANCODE_F11 && (e->key.mod & SDL_KMOD_CTRL) &&
            !(e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_SHIFT))) {
            if (!e->key.repeat) menu_bench_toggle();
            return;
        }
        if (e->key.scancode == SDL_SCANCODE_F8 && (e->key.mod & SDL_KMOD_CTRL) &&
            !(e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_SHIFT))) {
            if (!e->key.repeat) menu_problem_report();
            return;
        }
        [[fallthrough]];
    case SDL_EVENT_KEY_UP:
        if (!menu_takes_text()) return;
        if (ImGuiKey k = key_of(e->key.scancode)) menu_event_key(k, e->type == SDL_EVENT_KEY_DOWN);
        return;
    case SDL_EVENT_MOUSE_MOTION:
        if (menu_is_open()) menu_event_mouse_pos(e->motion.x * d, e->motion.y * d);
        return;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (!menu_is_open()) return;
        int b = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1
              : e->button.button == SDL_BUTTON_MIDDLE ? 2 : -1;
        if (b < 0) return;
        menu_event_mouse_pos(e->button.x * d, e->button.y * d);
        menu_event_mouse_button(b, e->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        return;
    }
    case SDL_EVENT_TEXT_INPUT:
        if (menu_takes_text()) {   // UTF-8 to code points
            for (const unsigned char *p = (const unsigned char *)e->text.text; p && *p;) {
                unsigned c = *p, n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
                c &= n ? 0x3Fu >> n : 0x7Fu;
                p++;
                for (; n && (*p & 0xC0) == 0x80; n--) c = c << 6 | (*p++ & 0x3F);
                if (c >= 0x20 && c != 0x7f) menu_event_char(c);
            }
        }
        return;
    case SDL_EVENT_MOUSE_WHEEL:
        if (menu_is_open()) menu_event_wheel(e->wheel.x, e->wheel.y);
        return;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        menu_event_focus(e->type == SDL_EVENT_WINDOW_FOCUS_GAINED);
        return;
    }
}
