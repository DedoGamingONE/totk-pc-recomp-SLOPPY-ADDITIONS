// Actors menu page (ui/actor_page.cpp): the actor watcher (TOTK_ACTOR_WATCHER).
#pragma once
void tab_actors(float scale);
bool actor_page_typing(void);   // its search field had the keyboard last frame
void actor_page_tick(void);     // each overlay frame: lets go of everything once the watcher is switched off
