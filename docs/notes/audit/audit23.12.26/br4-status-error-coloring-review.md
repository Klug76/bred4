# Architecture & UX Review: Coloring Status Row Error Notices in `bred4/br4`

**Context:** Single bottom status row rendered via a custom C17 ANSI emitter (no `ncurses`), currently painted with reverse video (`SGR 7`) over terminal default colors for a 7-second transient hold. Existing theme error color: `#F44747` (`244, 71, 71`).

---

## 1. Red Text vs. Red Background for Failure Notices

### Concrete Recommendation
Use **a red background bar with high-contrast foreground text**, rather than red text on the default background. Specifically, avoid relying on `SGR 7` (reverse video) to swap an arbitrary 24-bit foreground color (`#F44747`) with an unknown terminal default background. Instead, emit an explicit background (`SGR 48;2;244;71;71` or `48;5;...`) paired with an explicit high-contrast foreground (such as pure black `#000000` / `SGR 30` or bright white `#FFFFFF` / `SGR 97`—black yields a higher WCAG contrast ratio of **~6.3:1** against `#F44747` compared to white's **~3.3:1**), while keeping `SGR 7` strictly for monochrome fallback mode.

### Why It Reads Better & Safer
* **Fast Peripheral Scanning:** In a 1-row status bar at the extreme bottom edge of the viewport, a full-width or pill-shaped solid color block registers immediately in peripheral vision without requiring foveal focus on thin glyph strokes. Colored text on a dark or light terminal background requires reading the glyphs to notice the state change.
* **Color-Blind & Palette Safety:** Red text (`#F44747`) on a dark background (e.g., `#1E1E1E`) drops in perceived luminance contrast for users with protanopia (red-blindness), making thin red glyphs muddy and hard to read. A solid `#F44747` block paired with explicit black (`#000000`) or bright white text preserves strong luminance contrast regardless of red-cone sensitivity.
* **Protection Against Aggressive Terminal Palettes:** If a user runs a red-tinted terminal theme (e.g., Solarized, Gruvbox, or custom crimson backgrounds), red text can become completely invisible. An explicit background + foreground pair guarantees legible contrast regardless of the terminal's default background color.

### Main Failure Modes
1. **The `SGR 7` + `0xF44747` Trap:** Keeping `SGR 7` and only setting foreground `38;2;244;71;71` paints a `#F44747` background, **but the text color becomes the terminal's default background color**. On light-mode terminals (`#FFFFFF` background), white text on `#F44747` has only a **3.3:1 contrast ratio** (failing WCAG AA normal text). On mid-gray or red-tinted terminals, text becomes nearly unreadable.
2. **Red Text on Default Background (`SGR 27` + `38;2;244;71;71`):** Looks almost identical to normal buffer syntax highlighting at a glance, losing the visual distinction of a modal/transient status bar, and fails on red-ish terminal themes.

### Simpler Prototype Model
* **Color Modes:** Emit explicit `48;2;244;71;71` + `38;2;0;0;0` (or `48;5;<idx>` + `30` in 256-color mode).
* **Monochrome Mode:** Emit `SGR 7` (reverse video) only, with no color SGR codes.

---

## 2. Severity Modeling: `enum` vs. `bool is_error`

### Concrete Recommendation
Start with **`bool is_error`** (plus a text prefix) for the current implementation, rather than introducing a multi-tier `notice / warn / error` enum prematurely.

### Why & Migration Cost
* **Current Reality:** Today, `br4` only has two distinct behavioral states: informational confirmations (`"Saved (elevated; verified by child)"`, `"Save cancelled"`) and action-blocking failures (`"Cannot save file..."`, `"The file changed on disk and was not saved..."`). Notice that `"The file changed on disk and was not saved. Press Ctrl+S again to resolve."` is currently a **blocked save**—from the user's perspective, their `Ctrl+S` failed to write to disk, so treating it as an error (`is_error = true`) is completely accurate today.
* **Low Migration Cost:** Replacing `bool is_error` with `enum notice_level { NOTICE_INFO, NOTICE_WARN, NOTICE_ERROR }` later in C17 is a mechanical, compiler-checked refactor:
  1. Change the struct field and setter signature (`set_notice(..., enum notice_level level)`).
  2. The C compiler will immediately flag every call site if you change the function signature or name.
  3. Update the single `if (notice.is_error)` branch in the status-bar renderer to a `switch (notice.level)`.
  *Estimated migration effort: < 30 minutes across a C codebase.*

### Main Failure Modes
1. **Premature Taxonomy Churn:** Defining `WARN` before having a second theme color (`warn_color` quantized for 256-color mode, contrast-checked against foreground text, and documented) creates dead enum branches and forces arbitrary debates over whether `"Save cancelled"` is `INFO` or `WARN`.
2. **State Bloat in Transient Timer Logic:** Adding severities often tempts engineers into adding priority queues or different timeout durations (e.g., 4s for info, 7s for warn, 10s for error), complicating the 7-second hold and post-`sudo` redraw invariants.

### Simpler Prototype Model
```c
struct status_notice {
    char text[256];
    uint64_t expires_at_ms;
    bool is_error;
};
```
One boolean, one fixed 7000 ms timer, zero priority queueing.

---

## 3. Minimal Robust Rule Across Truecolor, 256-Color, Monochrome & Terminal Quirks

### Concrete Recommendation
Adopt a **three-part invariant** for every error notice:
1. **Always prepend a deterministic ASCII text prefix** (`"Error: "`) unless the message already starts with it, ensuring 100% clarity in monochrome, screen readers, and copy-pasted terminal logs.
2. **Never combine `SGR 7` with 24-bit/256-color sequences.** Use `SGR 7` *exclusively* in monochrome mode, and explicit `FG + BG` pairs in color modes.
3. **Always emit an explicit `SGR 0` reset** immediately after the status row (and before drawing the row) so post-`sudo` child output or terminal state drift cannot bleed attributes into the bar.

### Rendering Matrix by Capability

| Terminal Mode | Prefix | SGR Sequence Used | Visual Result |
| :--- | :--- | :--- | :--- |
| **Truecolor** | `Error: ` | `[0;38;2;0;0;0;48;2;244;71;71m` | Black text on `#F44747` bar |
| **256-Color** | `Error: ` | `[0;30;48;5;203m` *(nearest xterm-256 to `#F44747`)* | Black text on `#FF5F5F` bar |
| **Monochrome** | `Error: ` | `[0;7m` | Standard reverse-video bar |

### Pitfalls with `SGR 7` + 24-Bit Colors Across Terminals
* **Windows Terminal & VTE (GNOME Terminal, Tilix, XFCE):** Historically and in various versions, combining `SGR 7` with `38;2;r;g;b` and default background (`49`) exhibits inconsistent swap order—some versions swap the RGB value into the background while resolving default background to the indexed palette's color 0 rather than the true RGB background, producing unexpected dark-on-dark combinations.
* **kitty & iTerm2:** Both handle `SGR 7` + truecolor accurately, **but** iTerm2's "Minimum Contrast" accessibility slider automatically adjusts foreground colors against background colors. When `SGR 7` is active over a default background, iTerm2's contrast engine sometimes shifts the inverted foreground color unpredictably, whereas explicit `38;2` + `48;2` pairs behave deterministically.
* **Post-`sudo` Blocking Flow Corruption:** When spawning `sudo` on the controlling TTY, the child process or shell may alter terminal attributes or leave cursor/SGR state dirty. Because `br4` redraws the status row on resume, starting the status row render with `[0m` before applying the notice's SGR guarantees the 7-second hold renders cleanly on the very first frame after `sudo` exits.

### Main Failure Modes
1. **Relying on `SGR 27` (Reverse Off) Without Full Reset:** Leaving stale bold (`SGR 1`) or dim (`SGR 2`) attributes active from normal status-bar rendering can alter how 256-color or truecolor values render (e.g., `SGR 1` shifting ANSI colors to bright variants on older VTE/Windows builds).
2. **Truncating the Message Before Adding `"Error: "`:** If a long error path (`"Error: Cannot save file /very/long/path..."`) is truncated at `cols` without keeping `"Error: "` at index 0, the non-color indicator disappears on narrow terminals.

### Simpler Prototype Model
Format the rendered string buffer as `"[!] <message>"` or `"Error: <message>"` first, truncate to terminal width `cols`, and select **one** static SGR prefix string per color capability (`SGR_ERR_TRUECOLOR`, `SGR_ERR_256`, `SGR_ERR_MONO`) followed by `[0m` at column `cols`.

---

## 4. Full Colored Status Row vs. Compact Prefix Marker

### Concrete Recommendation
Keep the **full-width reverse-video status row** as the base container (preserving `br4`'s clean, low-state design), and use **a compact colored badge/prefix marker** (`[ERROR] ` or ` ERROR `) at the left edge of the status bar rather than painting the entire 80–200 column row solid red.

### Why a Compact Prefix Marker Is More Robust
* **Ergonomics & Visual Fatigue:** On modern wide terminals (160–240 columns), a full-width `#F44747` bar creates a massive, glaring neon-red rectangle across the bottom of the screen for a full 7 seconds. Even minor errors (like `"Save cancelled"` or `"File changed on disk"`) feel like a fatal crash alarm.
* **Superior Readability of Long Paths:** File-save errors frequently contain long filesystem paths. Standard reverse-video (`SGR 7`) for the message body preserves the user's familiar, high-contrast theme colors for reading paths, while a high-contrast red badge (` ERROR `) at column 0 anchors the eye immediately.
* **Zero Layout/State Complexity:** The status row remains a single row with the exact same `SGR 7` painting logic as normal notices—you simply emit a colored badge span for the first 7–8 characters and switch back to standard `SGR 7` for the rest of the line.

### Visual Comparison (80-Column Terminal)

**Option A: Full Red Bar**
```text
[38;2;0;0;0;48;2;244;71;71mError: Cannot save file: sudo authentication failed                    [0m
```
*High alarm, high glare on wide monitors, relies on red contrast across the entire path.*

**Option B: Compact Colored Badge + Standard Reverse Row (Recommended)**
```text
[38;2;0;0;0;48;2;244;71;71m ERROR [0;7m Cannot save file: sudo authentication failed              [0m
```
*Instant peripheral anchor at column 0, zero glare, full monochrome resilience (`[ERROR] ` in mono), and effortless reading of long error paths.*

### Main Failure Modes
1. **Badge Width Overflow on Ultra-Narrow Panes:** If a tmux pane is resized below ~15 columns, a 7-character ` ERROR ` badge eats half the row. Mitigate by degrading to `! ` if `cols < 24`.
2. **Missing Space Padding Inside the Badge:** Rendering `ERROR` without leading/trailing spaces (` ERROR `) makes the colored background flush against the glyphs, reducing legibility. Always pad with 1 space on each side (` ERROR `).

### Simpler Prototype Model
1. In monochrome mode (`NO_COLOR` / 1-bit TTY): render `"[ERROR] " + msg` inside the existing `SGR 7` row (zero new ANSI sequences).
2. In color modes (`256` / `truecolor`): render `" ERROR "` with black-on-red SGR (`30` + `48;2;244;71;71` or `48;5;203`), then emit `[0;7m` and render `" " + msg` padded to `cols`.
