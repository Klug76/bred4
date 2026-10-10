#include "win_d2d_wrap.h"

#include <d2d1.h>
#include <dwrite.h>

unsigned long win_d2d_wrap_abi_tag(void)
{
    return (unsigned long)(sizeof(ID2D1Factory) ^ sizeof(IDWriteFactory));
}
