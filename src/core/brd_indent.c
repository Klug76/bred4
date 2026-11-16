#include "brd_indent.h"
#include "brd_deriv.h"

BrdIndentPrefs brd_indent_defaults(BrdLang lang)
{
    return (BrdIndentPrefs){
        BRD_TAB_SIZE,
        BRD_INDENT_AUTO,
        lang != BRD_LANG_NONE,
    };
}
