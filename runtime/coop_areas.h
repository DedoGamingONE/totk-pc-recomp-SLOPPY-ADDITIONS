// Areas where every player plays alone: a text file someone edits by hand, one area a line, '#' starts a comment.
//   circle surface|depths <x> <z> <radius> [<lowest> <highest>] [<name>]
//   box surface|depths <x1> <z1> <x2> <z2> [<lowest> <highest>] [<name>]
// The games get them as "a [", a line "a c .." or "a b .." for each, "a ]".
#pragma once
#include "coop_text.h"

// Reads path into out as those lines; returns how many areas, 0 also when there is no file. What it cannot read it logs.
int areas_read(const char *path, CoopText *out, void (*log)(const char *fmt, ...) __attribute__((format(printf, 1, 2))));
