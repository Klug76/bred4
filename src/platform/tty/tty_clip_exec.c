#include "tty_clip_exec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Tool probes run once and cache: macOS ships pbpaste/pbcopy; Linux
 * boxes have xclip or xsel with their own flag dialects. Every command
 * is a fixed argv — the clipboard payload travels over the pipe, never
 * through the shell.
 */

typedef struct {
    bool (*read)(uint8_t **out, size_t *out_len);
    bool (*write)(const uint8_t *bytes, size_t len);
} ClipExec;

static ClipExec s_popen_backend;
static bool     s_popen_ready;
static int      s_tool;   /* index into the tool table, -1 = unknown */

static bool popen_ready(void);
static bool popen_read(uint8_t **out, size_t *out_len);
static bool popen_write(const uint8_t *bytes, size_t len);

static const struct {
    const char *read_cmd;
    const char *write_cmd;
} k_tools[] = {
    { "pbpaste", "pbcopy" },
    { "xclip -o -selection clipboard", "xclip -i -selection clipboard" },
    { "xsel -o --clipboard", "xsel -b --input" },
};

static bool exec_read(uint8_t **out, size_t *out_len)
{
    if (s_popen_backend.read) return s_popen_backend.read(out, out_len);
    if (!popen_ready()) return false;
    return popen_read(out, out_len);
}

static bool exec_write(const uint8_t *bytes, size_t len)
{
    if (s_popen_backend.write) return s_popen_backend.write(bytes, len);
    if (!popen_ready()) return false;
    return popen_write(bytes, len);
}

/* Probe the tool table with the read side: non-destructive (a write
 * probe would run pbcopy with empty stdin and CLEAR the clipboard). A
 * missing tool still spawns sh, so the exit status decides. */
static bool popen_ready(void)
{
    if (s_popen_ready) return s_tool >= 0;
    s_popen_ready = true;
    s_tool = -1;
    for (size_t i = 0; i < sizeof k_tools / sizeof k_tools[0]; i++) {
        FILE *p = popen(k_tools[i].read_cmd, "r");
        if (!p) continue;
        char drain[256];
        while (fread(drain, 1, sizeof drain, p) > 0) {
        }
        if (pclose(p) == 0) {
            s_tool = (int)i;
            break;
        }
    }
    return s_tool >= 0;
}

static bool popen_read(uint8_t **out, size_t *out_len)
{
    FILE *p = popen(k_tools[s_tool].read_cmd, "r");
    if (!p) return false;
    size_t cap = 4096, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) {
        pclose(p);
        return false;
    }
    for (;;) {
        if (len == cap) {
            size_t next = cap * 2;
            uint8_t *grown = (uint8_t *)realloc(buf, next);
            if (!grown) break;
            buf = grown;
            cap = next;
        }
        size_t n = fread(buf + len, 1, cap - len, p);
        len += n;
        if (n == 0) break;
    }
    int rc = pclose(p);
    if (rc != 0) {
        free(buf);
        return false;
    }
    *out = buf;
    *out_len = len;
    return true;
}

static bool popen_write(const uint8_t *bytes, size_t len)
{
    FILE *p = popen(k_tools[s_tool].write_cmd, "w");
    if (!p) return false;
    size_t n = fwrite(bytes, 1, len, p);
    int rc = pclose(p);
    return n == len && rc == 0;
}

void tty_clip_exec_set_backend(bool (*read)(uint8_t **, size_t *),
                               bool (*write)(const uint8_t *, size_t))
{
    if (read && write) {
        s_popen_backend.read = read;
        s_popen_backend.write = write;
    } else {
        s_popen_backend.read = NULL;
        s_popen_backend.write = NULL;
    }
}

bool tty_clip_exec_read(uint8_t **out, size_t *out_len)
{
    return exec_read(out, out_len);
}

bool tty_clip_exec_write(const uint8_t *bytes, size_t len)
{
    return exec_write(bytes, len);
}
