#pragma once
#include <stdint.h>

/*
 * brd_eaw.h — grid cells per codepoint from East Asian Width.
 * Wide|Fullwidth occupy 2 cells, everything else (including Ambiguous)
 * occupies 1. Tabs never reach this table: the clusterizer intercepts
 * them (tab width depends on the column).
 */

uint32_t brd_eaw_cells(uint32_t cp);