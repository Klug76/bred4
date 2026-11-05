#pragma once
#include <stdbool.h>
#include "core/brd_find_prefs.h"

/*
 * win_find_store.h — find/replace history persisted in find.ini.
 *
 * One owner, one file. Save merges with the disk copy so a second instance
 * keeps its newer entries; local order and flags win.
 */

bool win_find_store_load(BrdFindPrefs *out);
bool win_find_store_save(const BrdFindPrefs *in);
