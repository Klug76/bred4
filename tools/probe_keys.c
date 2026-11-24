/*
 * probe_keys.c — what does this terminal actually send?
 *
 * Standalone, no project headers:
 *     cc -O2 tools/probe_keys.c -o /tmp/probe_keys && /tmp/probe_keys
 *
 * Interactive mode needs a real tty; Ctrl+Q quits and prints a summary of
 * the distinct sequences seen. Stream mode for saved captures:
 *     /tmp/probe_keys --dump < capture.bin
 *
 * The point is to tell a terminal that drops a modifier (PuTTY sends plain
 * arrows for Shift+arrows) from one that sends the xterm form (CSI 1;2A),
 * to see which terminals consume a key locally, and to confirm that a
 * plain C0 chord such as Ctrl+T arrives as one byte.
 */

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define MAX_SEQ      64
#define MAX_EVENTS   256
#define HEX_BYTES    12
#define HEX_WIDTH    38
#define LABEL_MAX    200

typedef struct {
    unsigned char seq[MAX_SEQ];
    int           seq_len;
    int           count;
    char          label[LABEL_MAX];
} Event;

static Event g_events[MAX_EVENTS];
static int   g_event_count;
static int   g_dropped;

static struct termios g_saved;
static bool g_raw;

static int utf8_want(unsigned char c);
static int utf8_len(const unsigned char *b, int len, bool force);

static void tty_restore(void)
{
    if (g_raw)
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_saved);
    g_raw = false;
}

static void on_signal(int sig)
{
    tty_restore();
    _exit(1);
    (void)sig;
}

/* ── labels ─────────────────────────────────────────────────────────── */

static void cp_text(unsigned long cp, char *out, size_t cap)
{
    switch (cp) {
    case 8:   snprintf(out, cap, "Backspace"); break;
    case 9:   snprintf(out, cap, "Tab"); break;
    case 13:  snprintf(out, cap, "Enter"); break;
    case 27:  snprintf(out, cap, "Esc"); break;
    case 32:  snprintf(out, cap, "Space"); break;
    case 127: snprintf(out, cap, "Backspace"); break;
    default:
        if (cp >= 32 && cp < 127)
            snprintf(out, cap, "'%c'", (int)cp);
        else
            snprintf(out, cap, "U+%04lX", cp);
        break;
    }
}

static void add_mods(char *out, size_t cap, int mods)
{
    static const struct { int bit; const char *name; } m[] = {
        { 4, "Ctrl+" }, { 1, "Shift+" }, { 2, "Alt+" }, { 8, "Meta+" },
    };
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
        if (!(mods & m[i].bit)) continue;
        size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s", m[i].name);
    }
}

/* Numbers of a CSI body (ESC [ ... final): ';' and ':' both separate. */
static int parse_nums(const unsigned char *p, int len, unsigned long *vals,
                      int cap)
{
    int count = 0;
    unsigned long v = 0;
    bool have = false;
    for (int i = 0; i < len; i++) {
        unsigned char c = p[i];
        if (c >= '0' && c <= '9') {
            v = v * 10 + (unsigned long)(c - '0');
            have = true;
        } else if (c == ';' || c == ':') {
            if (count < cap) vals[count++] = have ? v : 0;
            v = 0;
            have = false;
        }
    }
    if (have && count < cap) vals[count++] = v;
    return count;
}

static void label_mouse_sgr(unsigned long b, unsigned long x, unsigned long y,
                            bool release, char *out, size_t cap)
{
    const char *btn = (b & 64) ? ((b & 3) == 0 ? "wheel up" : "wheel down")
                    : (b & 3) == 0 ? "left"
                    : (b & 3) == 1 ? "middle"
                    : (b & 3) == 2 ? "right" : "?";
    snprintf(out, cap, "Mouse SGR %s %lu,%lu%s%s%s", btn, x, y,
             (b & 32) ? " drag" : "", (b & 4) ? " Shift" : "",
             release ? " release" : "");
}

static void label_csi(const unsigned char *b, int n, char *out, size_t cap)
{
    if (n < 3) {
        snprintf(out, cap, "CSI (incomplete)");
        return;
    }
    if (n == 4 && b[2] == '[') {
        const char *k = b[3] == 'A' ? "F1" : b[3] == 'B' ? "F2"
                      : b[3] == 'C' ? "F3" : b[3] == 'D' ? "F4"
                      : b[3] == 'E' ? "F5" : "?";
        snprintf(out, cap,
                 "%s (Linux console ESC[[X; the second '[' is consumed)",
                 k);
        return;
    }
    if (b[2] == 'M') {   /* bare CSI M: three X10 payload bytes follow */
        if (n >= 6)
            snprintf(out, cap, "Mouse X10 press b=%u x=%u y=%u",
                     (unsigned)(b[3] - 32), (unsigned)(b[4] - 32),
                     (unsigned)(b[5] - 32));
        else
            snprintf(out, cap, "CSI M (X10 mouse, payload incomplete)");
        return;
    }
    unsigned char final = b[n - 1];
    int body_len = n - 3;
    const unsigned char *body = b + 2;
    unsigned long v[8];
    int vc = parse_nums(body, body_len, v, 8);

    if (final == 'M' || final == 'm') {
        if (body_len > 0 && body[0] == '<' && vc >= 3) {
            label_mouse_sgr(v[0], v[1], v[2], final == 'm', out, cap);
        } else {
            snprintf(out, cap, "CSI <...>%c", (int)final);
        }
        return;
    }
    if (final == 'I' && body_len == 0) { snprintf(out, cap, "Focus in"); return; }
    if (final == 'O' && body_len == 0) { snprintf(out, cap, "Focus out"); return; }
    if (final == 'R') {
        snprintf(out, cap, "Cursor position report (%lu;%lu)", vc > 0 ? v[0] : 0,
                 vc > 1 ? v[1] : 0);
        return;
    }
    if (final == 'u') {
        unsigned long cp = vc > 0 ? v[0] : 0;
        int mods = (vc >= 3 ? (int)v[2] : vc >= 2 ? (int)v[1] : 1) - 1;
        int event = vc >= 4 ? (int)v[3] : 1;
        char key[32];
        cp_text(cp, key, sizeof key);
        out[0] = 0;
        add_mods(out, cap, mods);
        size_t l = strlen(out);
        snprintf(out + l, cap - l, "%s%s (kitty, cp %lu)", key,
                 event == 2 ? " (repeat)" : event == 3 ? " (release)" : "", cp);
        return;
    }
    if (final == '~') {
        unsigned long code = vc > 0 ? v[0] : 0;
        int mods = (vc > 1 ? (int)v[1] : 1) - 1;
        const char *name = code == 1 ? "Home" : code == 2 ? "Insert"
                         : code == 3 ? "Delete" : code == 4 ? "End"
                         : code == 5 ? "PgUp" : code == 6 ? "PgDn"
                         : code == 7 ? "Home" : code == 8 ? "End"
                         : code == 11 ? "F1" : code == 12 ? "F2"
                         : code == 13 ? "F3" : code == 14 ? "F4"
                         : code == 15 ? "F5" : code == 17 ? "F6"
                         : code == 18 ? "F7" : code == 19 ? "F8"
                         : code == 20 ? "F9" : code == 21 ? "F10"
                         : code == 23 ? "F11" : code == 24 ? "F12"
                         : code == 25 ? "F13" : code == 26 ? "F14"
                         : code == 28 ? "F15" : code == 29 ? "F16"
                         : code == 31 ? "F17" : code == 32 ? "F18"
                         : code == 33 ? "F19" : code == 34 ? "F20"
                         : code == 200 ? "Paste start"
                         : code == 201 ? "Paste end" : NULL;
        out[0] = 0;
        if (code == 27 && vc >= 3) {
            char key[32];
            cp_text(v[2], key, sizeof key);
            add_mods(out, cap, (int)v[1] - 1);
            size_t l = strlen(out);
            snprintf(out + l, cap - l, "%s (modifyOtherKeys, cp %lu)", key,
                     v[2]);
            return;
        }
        add_mods(out, cap, mods);
        size_t l = strlen(out);
        if (name)
            snprintf(out + l, cap - l, "%s (CSI %lu~)", name, code);
        else
            snprintf(out + l, cap - l, "CSI %lu~", code);
        return;
    }

    const char *key = final == 'A' ? "Up" : final == 'B' ? "Down"
                    : final == 'C' ? "Right" : final == 'D' ? "Left"
                    : final == 'H' ? "Home" : final == 'F' ? "End"
                    : final == 'P' ? "F1" : final == 'Q' ? "F2"
                    : final == 'R' ? "F3" : final == 'S' ? "F4"
                    : final == 'Z' ? "Tab" : NULL;
    int mods = 0;
    if (final != 'Z' && vc >= 2 && v[1] >= 1) mods = (int)v[1] - 1;
    if (final == 'Z') mods = 1;   /* Shift+Tab */
    out[0] = 0;
    if (key) {
        add_mods(out, cap, mods);
        size_t l = strlen(out);
        snprintf(out + l, cap - l, "%s (CSI %.*s%c)", key, body_len, body,
                 (int)final);
    } else {
        snprintf(out, cap, "CSI %.*s%c", body_len, body, (int)final);
    }
}

static void label_ss3(const unsigned char *b, int n, char *out, size_t cap)
{
    if (n < 3) {
        snprintf(out, cap, "SS3 (incomplete)");
        return;
    }
    if (n >= 4 && b[2] >= '0' && b[2] <= '9') {
        int body_len = n - 3;
        unsigned long v[4];
        int vc = parse_nums(b + 2, body_len, v, 4);
        const char *key = b[n - 1] == 'A' ? "Up" : b[n - 1] == 'B' ? "Down"
                        : b[n - 1] == 'C' ? "Right" : b[n - 1] == 'D' ? "Left"
                        : b[n - 1] == 'H' ? "Home" : b[n - 1] == 'F' ? "End"
                        : NULL;
        int mods = vc >= 2 ? (int)v[1] - 1 : 0;
        out[0] = 0;
        add_mods(out, cap, mods);
        size_t l = strlen(out);
        if (key)
            snprintf(out + l, cap - l, "%s (SS3 %.*s%c)", key, body_len,
                     b + 2, (int)b[n - 1]);
        else
            snprintf(out + l, cap - l, "SS3 %.*s%c", body_len, b + 2,
                     (int)b[n - 1]);
        return;
    }
    const char *key = b[2] == 'A' ? "Up" : b[2] == 'B' ? "Down"
                    : b[2] == 'C' ? "Right" : b[2] == 'D' ? "Left"
                    : b[2] == 'H' ? "Home" : b[2] == 'F' ? "End"
                    : b[2] == 'P' ? "F1" : b[2] == 'Q' ? "F2"
                    : b[2] == 'R' ? "F3" : b[2] == 'S' ? "F4" : NULL;
    if (key)
        snprintf(out, cap, "%s (SS3, application cursor mode)", key);
    else
        snprintf(out, cap, "SS3 '%c'", (int)b[2]);
}

static void label_string(const char *kind, const unsigned char *b, int n,
                         char *out, size_t cap)
{
    int body = 2;
    int end = n;
    for (int i = 2; i < n; i++) {
        if (b[i] == 0x07) { end = i; break; }
        if (b[i] == 0x1B && i + 1 < n && b[i + 1] == '\\') { end = i; break; }
    }
    if (end > body + 60) end = body + 60;
    if (kind[0] == 'O' && n > 5 && b[2] == '5' && b[3] == '2')
        snprintf(out, cap, "OSC 52 clipboard (%d bytes)", n);
    else
        snprintf(out, cap, "%s \"%.*s\" (%d bytes)", kind, end - body,
                 b + body, n);
}

static void label_escape(const unsigned char *b, int n, char *out, size_t cap)
{
    if (b[1] == '[') { label_csi(b, n, out, cap); return; }
    if (b[1] == 'O') { label_ss3(b, n, out, cap); return; }
    if (b[1] == ']') { label_string("OSC", b, n, out, cap); return; }
    if (b[1] == 'P' || b[1] == '^' || b[1] == '_') {
        label_string(b[1] == 'P' ? "DCS" : b[1] == '^' ? "PM" : "APC",
                     b, n, out, cap);
        return;
    }
    if (b[1] == 0x1B) { snprintf(out, cap, "Esc (first of two)"); return; }
    if (b[1] < 0x20) {
        snprintf(out, cap, "Esc + 0x%02x", b[1]);
        return;
    }
    if (b[1] < 0x7F) {
        snprintf(out, cap, "Alt+'%c' (ESC prefix)", b[1]);
        return;
    }
    unsigned long cp = 0;
    unsigned char c = b[1];
    int want = utf8_want(c);
    if (want && n >= 1 + want) {
        cp = c & (0x7Fu >> want);
        for (int i = 2; i < 1 + want; i++)
            cp = (cp << 6) | (b[i] & 0x3Fu);
        snprintf(out, cap, "Alt+U+%04lX (ESC + UTF-8)", cp);
    } else {
        snprintf(out, cap, "Alt + raw bytes");
    }
}

static void label_c0(unsigned char c, char *out, size_t cap)
{
    if (c == 0x00) { snprintf(out, cap, "NUL (Ctrl+Space / Ctrl+@)"); return; }
    if (c >= 0x01 && c <= 0x1A) {
        snprintf(out, cap, "Ctrl+%c", 'A' + (c - 1));
        return;
    }
    if (c == 0x1B) { snprintf(out, cap, "Esc"); return; }
    if (c == 0x1C) { snprintf(out, cap, "Ctrl+\\"); return; }
    if (c == 0x1D) { snprintf(out, cap, "Ctrl+]"); return; }
    if (c == 0x1E) { snprintf(out, cap, "Ctrl+^"); return; }
    if (c == 0x1F) { snprintf(out, cap, "Ctrl+_"); return; }
    if (c == 0x7F) { snprintf(out, cap, "Backspace (DEL)"); return; }
    snprintf(out, cap, "0x%02x", c);
}

static void label_text(const unsigned char *b, int n, char *out, size_t cap)
{
    size_t used = 0;
    snprintf(out, cap, "Text \"");
    used = strlen(out);
    for (int i = 0; i < n && used + 6 < cap; i++) {
        unsigned char c = b[i];
        if (c == '"' || c == '\\') {
            out[used++] = '\\';
            out[used++] = (char)c;
        } else if (c >= 0x20 && c < 0x7F) {
            out[used++] = (char)c;
        } else {
            out[used++] = '.';
        }
    }
    out[used] = 0;
    snprintf(out + used, cap - used, "\"");
}

static void label_event(const unsigned char *b, int n, char *out, size_t cap)
{
    if (n == 1 && (b[0] < 0x20 || b[0] == 0x7F)) {
        label_c0(b[0], out, cap);
        return;
    }
    if (n == 1 && b[0] < 0x80) {
        label_text(b, 1, out, cap);
        return;
    }
    if (b[0] == 0x1B) { label_escape(b, n, out, cap); return; }
    if (b[0] < 0x20 || b[0] == 0x7F) { label_c0(b[0], out, cap); return; }
    if (b[0] < 0x7F) { label_text(b, n, out, cap); return; }
    unsigned long cp = 0;
    unsigned char c = b[0];
    int want = utf8_want(c);
    if (want && n >= want) {
        cp = c & (0x7Fu >> want);
        for (int i = 1; i < want; i++)
            cp = (cp << 6) | (b[i] & 0x3Fu);
        char key[32];
        cp_text(cp, key, sizeof key);
        snprintf(out, cap, "Text %s (UTF-8)", key);
    } else if (n == 1) {
        snprintf(out, cap, "Raw byte 0x%02x", b[0]);
    } else {
        snprintf(out, cap, "Raw %d bytes", n);
    }
}

/* ── event splitting ────────────────────────────────────────────────── */

static int utf8_want(unsigned char c)
{
    if (c >= 0xC2 && c <= 0xDF) return 2;
    if (c >= 0xE0 && c <= 0xEF) return 3;
    if (c >= 0xF0 && c <= 0xF4) return 4;
    return 0;   /* continuation byte or an invalid lead */
}

/* Length of the valid UTF-8 sequence at the front, 1 for a bad byte,
 * 0 while a valid prefix still waits for its continuation bytes. */
static int utf8_len(const unsigned char *b, int len, bool force)
{
    int want = utf8_want(b[0]);
    if (!want) return 1;
    int have = 1;
    while (have < want && have < len && (b[have] & 0xC0) == 0x80) have++;
    if (have < want) return (have == len && !force) ? 0 : 1;
    return want;
}

static int event_len(const unsigned char *b, int len, bool force)
{
    if (len <= 0) return 0;
    unsigned char c = b[0];
    if (c != 0x1B) {
        if (c < 0x20 || c == 0x7F) return 1;
        if (c < 0x80) {
            int n = 1;
            while (n < len && b[n] >= 0x20 && b[n] < 0x7F) n++;
            return n;
        }
        return utf8_len(b, len, force);
    }
    if (len == 1) return force ? 1 : 0;
    if (b[1] == 0x1B) return 1;   /* two presses, the app rule */
    if (b[1] == '[') {
        if (len >= 3 && b[2] == '[')
            return (len >= 4 || force) ? (len < 4 ? len : 4) : 0;
        int i = 2;
        while (i < len && !(b[i] >= 0x40 && b[i] <= 0x7E)) i++;
        if (i < len) {
            if (b[i] == 'M' && i == 2) {   /* X10 payload follows */
                if (len >= 6) return 6;
                return force ? len : 0;
            }
            return i + 1;
        }
        return force ? len : 0;
    }
    if (b[1] == 'O') {
        if (len >= 3 && b[2] >= '0' && b[2] <= '9') {
            int i = 2;
            while (i < len && !(b[i] >= 0x40 && b[i] <= 0x7E)) i++;
            if (i < len) return i + 1;
            return force ? len : 0;
        }
        if (len >= 3) return 3;
        return force ? len : 0;
    }
    if (b[1] == ']' || b[1] == 'P' || b[1] == '^' || b[1] == '_') {
        for (int i = 2; i < len; i++) {
            if (b[i] == 0x07) return i + 1;
            if (b[i] == 0x1B && i + 1 < len && b[i + 1] == '\\') return i + 2;
        }
        if (len > 300) return len;
        return force ? len : 0;
    }
    if (b[1] < 0x20) return force ? 2 : 0;
    if (b[1] < 0x80) return 2;
    int elen = utf8_len(b + 1, len - 1, force);
    return elen ? 1 + elen : 0;
}

/* ── output ─────────────────────────────────────────────────────────── */

static void hex_column(const unsigned char *b, int n, char *out, size_t cap)
{
    size_t used = 0;
    out[0] = 0;
    for (int i = 0; i < n && i < HEX_BYTES && used + 4 < cap; i++) {
        int k = snprintf(out + used, cap - used, "%02x ", b[i]);
        if (k < 0) break;
        used += (size_t)k;
    }
    if (n > HEX_BYTES) {
        int k = snprintf(out + used, cap - used, ".. ");
        if (k > 0) used += (size_t)k;
    }
    while (used < HEX_WIDTH && used + 2 < cap) out[used++] = ' ';
    out[used] = 0;
}

static void record(const unsigned char *b, int n, const char *label)
{
    for (int i = 0; i < g_event_count; i++) {
        if (g_events[i].seq_len != (n < MAX_SEQ ? n : MAX_SEQ)) continue;
        if (memcmp(g_events[i].seq, b, (size_t)g_events[i].seq_len) != 0)
            continue;
        g_events[i].count++;
        return;
    }
    if (g_event_count >= MAX_EVENTS) {
        g_dropped++;
        return;
    }
    Event *e = &g_events[g_event_count++];
    e->seq_len = n < MAX_SEQ ? n : MAX_SEQ;
    memcpy(e->seq, b, (size_t)e->seq_len);
    e->count = 1;
    snprintf(e->label, sizeof e->label, "%s", label);
}

static void emit(const unsigned char *b, int n)
{
    char label[LABEL_MAX];
    char hex[HEX_WIDTH + 32];
    label_event(b, n, label, sizeof label);
    hex_column(b, n, hex, sizeof hex);
    printf("%s %s\n", hex, label);
    fflush(stdout);
    record(b, n, label);
}

static void print_summary(void)
{
    printf("\n--- distinct sequences: %d ---\n", g_event_count);
    for (int i = 0; i < g_event_count; i++) {
        const Event *e = &g_events[i];
        char hex[HEX_WIDTH + 32];
        hex_column(e->seq, e->seq_len, hex, sizeof hex);
        printf("%3d  %s %s\n", e->count, hex, e->label);
    }
    if (g_dropped) printf("(%d distinct sequences not stored)\n", g_dropped);
}

/* ── modes ──────────────────────────────────────────────────────────── */

static void print_header(void)
{
    struct winsize ws;
    printf("probe_keys — what this terminal actually sends\n");
    printf("  TERM=%-24s TERM_PROGRAM=%s %s\n",
           getenv("TERM") ? getenv("TERM") : "-",
           getenv("TERM_PROGRAM") ? getenv("TERM_PROGRAM") : "-",
           getenv("TERM_PROGRAM_VERSION") ? getenv("TERM_PROGRAM_VERSION") : "");
    printf("  COLORTERM=%-19s SSH_CONNECTION=%s\n",
           getenv("COLORTERM") ? getenv("COLORTERM") : "-",
           getenv("SSH_CONNECTION") ? getenv("SSH_CONNECTION") : "-");
    printf("  LANG=%-24s LC_ALL=%s\n",
           getenv("LANG") ? getenv("LANG") : "-",
           getenv("LC_ALL") ? getenv("LC_ALL") : "-");
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0)
        printf("  size %ux%u\n", (unsigned)ws.ws_col, (unsigned)ws.ws_row);
    printf("\n  Shift+Up as 1b 5b 31 3b 32 41 = the terminal sends the modifier;\n"
           "  the same bytes as plain Up = Shift dropped; no line at all = the\n"
           "  terminal consumed the key. Ctrl+T should be one byte 14; Alt+S\n"
           "  should be 1b 73 with Option-as-Meta.\n\n"
           "  Ctrl+Q quits and prints the summary.\n\n");
}

static int run_dump(void)
{
    size_t cap = 1u << 16, len = 0;
    unsigned char *buf = (unsigned char *)malloc(cap);
    if (!buf) return 2;
    for (;;) {
        if (len == cap) {
            unsigned char *nb = (unsigned char *)realloc(buf, cap * 2);
            if (!nb) { free(buf); return 2; }
            buf = nb;
            cap *= 2;
        }
        ssize_t k = read(STDIN_FILENO, buf + len, cap - len);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        len += (size_t)k;
    }
    int off = 0;
    while (off < (int)len) {
        int el = event_len(buf + off, (int)len - off, true);
        if (el <= 0) el = 1;
        emit(buf + off, el);
        off += el;
    }
    free(buf);
    print_summary();
    return 0;
}

static int run_interactive(void)
{
    if (!isatty(STDIN_FILENO)) {
        fprintf(stderr, "probe_keys: stdin is not a terminal; "
                        "use --dump < captured-file\n");
        return 2;
    }
    if (tcgetattr(STDIN_FILENO, &g_saved) != 0) {
        perror("probe_keys: tcgetattr");
        return 2;
    }
    struct termios t = g_saved;
    t.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR
                   | ICRNL | IXON | IXOFF | IXANY);
    t.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~(CSIZE | PARENB);
    t.c_cflag |= CS8;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &t) != 0) {
        perror("probe_keys: tcsetattr");
        return 2;
    }
    g_raw = true;
    atexit(tty_restore);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGQUIT, on_signal);

    print_header();
    unsigned char pend[4096];
    int plen = 0;
    for (;;) {
        int n = event_len(pend, plen, false);
        if (n > 0) {
            bool quit = (n == 1 && pend[0] == 0x11);
            emit(pend, n);
            memmove(pend, pend + n, (size_t)(plen - n));
            plen -= n;
            if (quit) break;
            continue;
        }
        struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN,
                            .revents = 0 };
        int r = poll(&p, 1, plen ? 40 : 150);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) {
            if (plen > 0) {
                n = event_len(pend, plen, true);
                if (n <= 0) n = plen;
                emit(pend, n);
                memmove(pend, pend + n, (size_t)(plen - n));
                plen -= n;
            }
            continue;
        }
        ssize_t k = read(STDIN_FILENO, pend + plen,
                         sizeof pend - (size_t)plen);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        plen += (int)k;
    }
    tty_restore();
    print_summary();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--dump") == 0) return run_dump();
    if (argc > 1 && (strcmp(argv[1], "-h") == 0
                     || strcmp(argv[1], "--help") == 0)) {
        printf("usage: probe_keys          interactive (needs a tty)\n"
               "       probe_keys --dump   decode a captured byte stream\n");
        return 0;
    }
    return run_interactive();
}
