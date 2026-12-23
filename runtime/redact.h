// Takes private details out of the text files of a problem report (problem_report.c). The rules are those of the
// companion's report, installer/companion/report.py Redactor: change both together.
#pragma once
#include <stddef.h>

typedef void (*RedactPut)(void *out, const char *text, size_t n);

void redact_reset(void);
// Replaces what with the tag from now on, case ignored and / equal to \. A value of 1 or 2 characters is ignored: it
// would eat the text. Values are tried in the order they were added, so a folder goes before the one it is in.
void redact_add(const char *what, const char *tag);
// Sends text to put with the added values replaced, and also: a *.keys file with its folder by <keys>, a run of exactly
// 32 hex digits (the length of a Switch key) by <hex32>, an e-mail address by <email>.
void redact_text(RedactPut put, void *out, const char *text, size_t n);
