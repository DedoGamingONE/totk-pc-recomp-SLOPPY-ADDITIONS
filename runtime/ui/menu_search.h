// Finding a setting by typing (ui/menu_search.cpp): how well a typed query matches one menu row, and the other words
// players use for a setting. No ImGui and no state: ui/menu.cpp builds the rows to score and draws the results, and
// tests/menu_search_test.cpp checks the scoring on its own.
#pragma once

// How well query matches a row, 0 for no match and higher for better. Case is ignored for ASCII, and '_', '-', '/',
// '&' and other punctuation count as spaces. Every word of the query must match a word of one of the texts: the start
// of a word or a whole word counts most, then a word inside another, then a word one or two typos away (one for words
// of four to six letters, two from seven), then, in the label only, letters in order ("rndr scl"). The label counts
// most, then the aliases and the setting's key, then the section and page names, the description least. Any text may
// be NULL.
int search_score(const char *query, const char *label, const char *aliases, const char *key, const char *group,
                 const char *page, const char *desc);

// The other words for a row (key: a setting's TOTK_ name, or a row id such as "QUICKSAVE_KEY#0"), "" for none: what
// players call the feature ("fps", "vsync", "photo mode", "F6") where the label says it another way.
const char *search_aliases(const char *key);
