#include "win_enc_ui.h"
#include <wchar.h>

int win_enc_combo_index(BrdEncoding e)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    for (size_t i = 0; i < n; i++)
        if (list[i] == e) return (int)i;
    return 0;   /* unknown enc -> UTF-8 (first) */
}

BrdEncoding win_enc_at_combo_index(int i)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    return (i >= 0 && (size_t)i < n) ? list[i] : BRD_ENC_UTF8;
}

void win_enc_name_w(BrdEncoding e, WCHAR *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, brd_enc_name(e), -1, out, (int)cap);
    out[cap - 1] = 0;
}
