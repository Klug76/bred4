#include "brd_eaw.h"
#include "brd_unicode_tables.h"

uint32_t brd_eaw_cells(uint32_t cp)
{
    return brd_uni_range_has(brd_uni_eaw_wide, brd_uni_eaw_wide_count, cp)
               ? 2u : 1u;
}