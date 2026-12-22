// The layout editor (ui/layout_edit.cpp): the game's own menu stays on the screen and its panels are dragged and
// stretched with the mouse. It takes the F1 menu's place while it runs. Present path only.
#pragma once

enum { LAYOUT_EDIT_NAMES = 65 };
// The saved layouts for the choice on the Inventory+ page, the game's own ("") first; how many.
int layout_edit_names(const char **vals, const char **names, int max);
void layout_edit_chosen(void);         // that choice changed the setting
void layout_edit_start(void);
void layout_edit_stop(void);           // the menu closed: unsaved changes stay on the screen and in the editor
bool layout_edit_on(void);
bool layout_edit_frame(float scale);   // false: the player is done, the menu closes
bool layout_edit_save(const char *name);
void layout_edit_type(const char *name);        // the test hook: the text of the name field
