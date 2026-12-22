// The TotK Companion (installer/companion, docs/companion.md): the F1 rows that open one of its pages.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int companion_supported(void);            // 1 when build-cache/rebuild.txt names a setup that has the companion
int companion_running(void);              // 1 when the companion's instance.json names a live process
int companion_open(const char *page);     // start it on page ("home", "report", ...) or show that page in the running
                                          // one; 1 when the command started. The game never waits for it.

#ifdef __cplusplus
}
#endif
