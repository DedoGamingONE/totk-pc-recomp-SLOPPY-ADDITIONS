#pragma once

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include "armor_sets.h"

namespace wardrobe {
struct Group {
    std::string key, title, search;
    std::vector<int> items;
    int best[ARMOR_PARTS] = {-1, -1, -1};
    bool complete() const { return best[0] >= 0 && best[1] >= 0 && best[2] >= 0; }
};

inline std::string fold(std::string text) {
    for (char &c : text)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return text;
}

// Suffixes are display hints only. Unknown slots still appear in the expanded list.
inline int slot(const char *actor) {
    const char *suffix = strrchr(actor, '_');
    if (!suffix) return -1;
    if (!strcmp(suffix, "_Head")) return ARMOR_HEAD;
    if (!strcmp(suffix, "_Upper")) return ARMOR_UPPER;
    if (!strcmp(suffix, "_Lower")) return ARMOR_LOWER;
    return -1;
}

inline std::vector<Group> group(const ArmorPouch &pouch, const ArmorPiece *pieces) {
    std::vector<Group> rows;
    for (int i = 0; i < pouch.count; i++) {
        const auto &pc = pieces[i];
        const char *actor = pouch.actor[i];
        bool series = *pc.series && strcmp(pc.series, "None") && strcmp(pc.series, "Default");
        std::string key = series ? std::string("s:") + pc.series : std::string("a:") + actor;
        auto it = std::find_if(rows.begin(), rows.end(), [&](const Group &g) { return g.key == key; });
        if (it == rows.end()) {
            rows.emplace_back();
            it = rows.end() - 1;
            it->key = key;
            it->title = series ? pc.series : pc.name;
        }
        it->items.push_back(i);
        it->search += std::string(" ") + actor + " " + pc.name + " " + pc.series;
        for (int j = 0; j < pc.nfx; j++) it->search += std::string(" ") + pc.fx[j];
        int p = pc.slot_tag ? pc.slot_tag - 1 : slot(actor);
        if (p >= 0 && (it->best[p] < 0 || pc.rank > pieces[it->best[p]].rank)) it->best[p] = i;
    }
    std::sort(rows.begin(), rows.end(), [](const Group &a, const Group &b) { return a.title < b.title; });
    return rows;
}
} // namespace wardrobe
