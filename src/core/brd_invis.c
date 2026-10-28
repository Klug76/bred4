#include "brd_invis.h"

bool brd_invis_base(uint32_t cp)
{
    return cp == 0x200Cu || cp == 0x200Du || cp == 0xFEFFu
        || (cp >= 0xFE00u && cp <= 0xFE0Fu);
}
