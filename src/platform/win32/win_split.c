#include "win_split.h"

int win_split_permille_or_default(int permille)
{
    if (permille < WIN_SPLIT_PERMILLE_MIN
        || permille > WIN_SPLIT_PERMILLE_MAX)
        return WIN_SPLIT_PERMILLE_DEFAULT;
    return permille;
}

int win_split_permille_clamp(int permille)
{
    if (permille < WIN_SPLIT_PERMILLE_MIN) return WIN_SPLIT_PERMILLE_MIN;
    if (permille > WIN_SPLIT_PERMILLE_MAX) return WIN_SPLIT_PERMILLE_MAX;
    return permille;
}

int win_split_half(int avail, int permille, int min_pane)
{
    if (avail <= 0) return 0;
    permille = win_split_permille_or_default(permille);
    if (min_pane < 0) min_pane = 0;

    int half = (int)(((long long)avail * permille + 500) / 1000);
    if (avail < min_pane * 2) return avail / 2;
    if (half < min_pane) half = min_pane;
    if (half > avail - min_pane) half = avail - min_pane;
    return half;
}

int win_split_permille_at_half(int avail, int half)
{
    if (avail <= 0) return WIN_SPLIT_PERMILLE_DEFAULT;
    if (half < 0) half = 0;
    if (half > avail) half = avail;

    int permille = (int)(((long long)half * 1000 + avail / 2) / avail);
    return win_split_permille_clamp(permille);
}
