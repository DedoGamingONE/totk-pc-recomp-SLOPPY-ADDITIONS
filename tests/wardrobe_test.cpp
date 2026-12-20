// Build with clang++ -std=c++17 -I runtime tests/wardrobe_test.cpp -o build/wardrobe_test.exe
#include "ui/wardrobe.h"
#include <cassert>
#include <cstdio>

int main() {
    ArmorPouch pouch = {};
    ArmorPiece pieces[ARMOR_POUCH_SIZE] = {};
    assert(wardrobe::group(pouch, pieces).empty());
    auto add = [&](const char *actor, const char *series, int rank = 1) {
        int i = pouch.count++;
        strcpy(pouch.actor[i], actor);
        strcpy(pieces[i].name, actor);
        strcpy(pieces[i].series, series);
        pieces[i].rank = rank;
    };
    add("A_Head", "Climb");
    add("B_Head", "Climb", 4);
    add("A_Upper", "Climb");
    add("CustomBoots", "Climb");
    pieces[2].nfx = 1;
    strcpy(pieces[2].fx[0], "ClimbSpeedUp");
    auto rows = wardrobe::group(pouch, pieces);
    assert(rows.size() == 1 && !rows[0].complete());
    assert(rows[0].best[ARMOR_HEAD] == 1 && rows[0].items.size() == 4);
    assert(wardrobe::fold(rows[0].search).find("climbspeedup") != std::string::npos);
    pieces[3].slot_tag = ARMOR_LOWER + 1;
    rows = wardrobe::group(pouch, pieces);
    assert(rows[0].complete() && rows[0].best[ARMOR_LOWER] == 3);
    pieces[3].slot_tag = 0;
    add("A_Lower", "Climb");
    add("Mask", "");
    add("Mask", "");
    add("Other", "None");
    rows = wardrobe::group(pouch, pieces);
    assert(rows.size() == 3 && rows[0].complete() && rows[1].items.size() == 2);
    assert(rows[0].items.size() == 5 && !rows[2].complete());
    while (pouch.count < ARMOR_POUCH_SIZE) add("Mask", "");
    rows = wardrobe::group(pouch, pieces);
    assert(rows[1].items.size() == ARMOR_POUCH_SIZE - 6);
    assert(rows[0].title == "Climbing");
    assert(wardrobe::fold(rows[0].search).find("climbing") != std::string::npos);
    pouch.count = 0;
    add("A_Head", "TestOutfit");
    add("A_Upper", "TestOutfit");
    strcpy(pieces[0].name, "Fluffy Cat Cowl");
    strcpy(pieces[1].name, "Fluffy Cat Mittens");
    rows = wardrobe::group(pouch, pieces);
    assert(rows[0].title == "Fluffy Cat" && rows[0].key == "s:TestOutfit");
    assert(rows[0].search.find("TestOutfit") != std::string::npos);
    assert(!strcmp(wardrobe::piece_label(rows[0], pieces[0].name), "Cowl"));
    assert(!strcmp(wardrobe::piece_label(rows[0], "Fluffy Catfish"), "Fluffy Catfish"));
    assert(!strcmp(wardrobe::piece_label(rows[0], "Fluffy Cat"), "Fluffy Cat"));
    strcpy(pieces[1].name, "Travel Shirt");
    assert(wardrobe::group(pouch, pieces)[0].title == "Test Outfit");
    const std::string item = "climbing boots cold resistance";
    assert(wardrobe::match(item, "") == 0);
    assert(wardrobe::match(item, "climbing") < wardrobe::match(item, "clmb"));
    assert(wardrobe::match(item, "clmb bts") < 10000);
    assert(wardrobe::match(item, "boots clibing") < 10000);
    assert(wardrobe::match(item, "cold resistence") < 10000);
    assert(wardrobe::match(item, "  cold  boots ") < 10000);
    assert(wardrobe::match(item, "cold helmet") >= 10000);
    puts("Armor grouping and fuzzy search tests passed");
}
