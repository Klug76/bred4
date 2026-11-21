#include "utest.h"
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_prompt.h"

/* The pure completion piece: no app, no FS. */

UTEST(TtyPrompt, LcpCommonPrefix)
{
    char out[64];

    const char *two[] = { "foo.txt", "food.txt" };
    ASSERT_EQ(3u, tty_prompt_lcp(two, 2, out, sizeof out));
    ASSERT_TRUE(memcmp(out, "foo", 3) == 0);

    const char *one[] = { "abc" };
    ASSERT_EQ(3u, tty_prompt_lcp(one, 1, out, sizeof out));

    const char *div[] = { "ab1", "ax2" };
    ASSERT_EQ(1u, tty_prompt_lcp(div, 2, out, sizeof out));

    ASSERT_EQ(0u, tty_prompt_lcp(div, 0, out, sizeof out));
    ASSERT_EQ(0u, tty_prompt_lcp(NULL, 2, out, sizeof out));
}

UTEST(TtyPrompt, LcpClampsToCap)
{
    const char *names[] = { "abcdef", "abcdefg" };
    char out[4];
    ASSERT_EQ(4u, tty_prompt_lcp(names, 2, out, sizeof out));
    ASSERT_TRUE(memcmp(out, "abcd", 4) == 0);
}

UTEST_MAIN()
