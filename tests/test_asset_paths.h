#ifndef BRED4_TEST_ASSET_PATHS_H
#define BRED4_TEST_ASSET_PATHS_H

#include <stdbool.h>
#include <stdio.h>

/* Resolve a curated sample by bare name. The search starts at the
 * platform-provided root and falls back to the repository-relative roots
 * (ctest runs from a build directory), each walked through the View →
 * Syntax group directories and the role directories. */
static bool asset_find_path(const char *name, char *out, size_t cap)
{
    static const char *roots[] = {
#ifdef BRED4_TEST_ASSETS_DIR
        BRED4_TEST_ASSETS_DIR "/",
#endif
        "assets/", "../assets/", "../../assets/", "../../../assets/"
    };
    static const char *subdirs[] = {
        "", "lex/programming/", "lex/scripting/", "lex/web/", "lex/data/",
        "lex/cad/", "lex/build/", "lex/vcs/", "render/", "perf/", "encodings/"
    };

    for (size_t r = 0; r < sizeof(roots) / sizeof(roots[0]); r++) {
        for (size_t d = 0; d < sizeof(subdirs) / sizeof(subdirs[0]); d++) {
            snprintf(out, cap, "%s%s%s", roots[r], subdirs[d], name);
            FILE *f = fopen(out, "rb");
            if (!f) continue;
            fclose(f);
            return true;
        }
    }
    return false;
}

#endif
