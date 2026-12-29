# Bred4 Search-Highlight Overlay Design Recommendations

## Executive Summary

| Dimension | Recommended Approach | Prototype Simplification |
| :--- | :--- | :--- |
| **1. Emphasis** | **Decoupled "Strong Find" color** for current match (`find_current`); selection paints independently on top. | Two fixed semantic tokens (`find.match`, `find.currentMatch`) painted strictly underneath the OS selection layer. |
| **2. Encoding** | **Filled background + 1px hairline border** on GUI; **reverse video / high-contrast background** on Terminal. | Solid background fills only across all three frontends (skip borders until multi-line geometry is needed). |
| **3. Focus** | **Keep all find highlights unchanged** when the window loses focus; only let the OS selection dim/unfocused-tint naturally. | Zero window-focus state listeners in the search overlay renderer. |
| **4. High Contrast & Mono** | **Non-color structural cues** (1px solid/dashed borders on GUI; reverse video + underline on Terminal). | High Contrast uses `Highlight`/`HighlightText` inverted pairs; Terminal uses `reverse` (current) and `underline` (other). |

---

## 1. Emphasis: Dedicated Current-Match Color vs. Selection Color

### Recommendation
**Give the current match its own dedicated "strong find" color (`find.currentMatch`), and paint the real editor selection independently on top.** 

Do not conflate "active search cursor" with "editor text selection." In the paint stack (bottom to top), render:
1. Editor background
2. Other search matches (`find.match` — low-alpha tint)
3. Current search match (`find.currentMatch` — higher-alpha or saturated tint)
4. Real editor selection (`selection.background` — semi-transparent OS selection)
5. Syntax-highlighted text glyphs and caret

When the user executes "Find Next," moving the selection to the current match naturally layers the selection fill over `find.currentMatch`. When the user clicks elsewhere or extends a selection, the selection moves away cleanly while `find.currentMatch` remains clearly anchored at the last stepped match.

### Failure Modes of "Current = Selection Color"
* **Phantom Selection Ambiguity:** When the user clicks elsewhere to edit nearby code while keeping the find panel open, painting the old match in the selection color makes it look like a multi-cursor or sticky selection. Users attempting to type or copy may get confused about which highlighted region is actually active for keyboard input.
* **Layer-Stacking Mud:** When the current match *is* selected (the default state right after pressing Enter), painting OS selection over `find.match` or doubling the selection fill creates unpredictable alpha blending. On macOS AppKit (`NSColor.selectedTextBackgroundColor`) and Windows, system selection colors are often opaque or calibrated specifically for contrast against normal text, washing out syntax highlighting when stacked.
* **Inactive Window Erasure:** On both Windows and macOS, the system selection color automatically shifts to a muted neutral gray when the window loses focus. If `find.currentMatch` relies on the selection color, losing focus drops the current match's visual hierarchy down to nearly the same luminance as the dim `find.match` background.

### Simpler Prototype Model
Define just **two static RGBA overlay colors** per theme (e.g., muted amber at ~20% opacity for `find.match`, and vivid amber/orange at ~45% opacity for `find.currentMatch`). Render them strictly below the existing selection layer with no special-case logic for whether the current match intersects the selection.

---

## 2. Encoding: Filled Rectangles vs. 1px Outline or Underline

### Recommendation
**Use a subtle filled rectangle for all matches, paired with a 1px crisp border (stroke) specifically on the current match for GUI frontends; use filled background / reverse video on the terminal.**

* **Why fills alone fall short:** A fill bright enough to make `find.currentMatch` pop at a glance will inevitably reduce contrast for colored syntax tokens (especially warm-colored strings, numbers, or warnings against a yellow/orange fill).
* **Why outlines alone fall short:** A 1px outline around a single character (like `;` or `i`) or a multi-line wrapped match creates visual clutter, and outlines collide with box-drawing characters, underlines (diagnostics/links), and adjacent glyph ascenders/descenders.
* **Why Fill + 1px Border wins:** A low-opacity fill gives immediate peripheral "blob" detection when scanning a large file, while a 1px border on `find.currentMatch` provides a sharp anchor without requiring an opaque, syntax-destroying background fill. For multi-line or wrapped matches, draw a continuous polygon outline or per-line rounded rects with open inner edges.
* **Emoji handling:** Color emoji (`Apple Color Emoji`, `Segoe UI Emoji`) ignore foreground text color and render full-bleed bitmaps. A background fill + 1px border frames an emoji cleanly without clipping or tinting its pixels.

### Failure Modes
* **1px Outlines on Multi-line / Wrapped Matches:** Drawing naive per-segment bounding boxes around a match that wraps across two lines creates a jarring double horizontal line through the middle of the match. Computing merged polygon contours adds geometry complexity across AppKit (`NSBezierPath`) and Windows (`Direct2D` / `GDI`).
* **Subpixel Clipping on Dense Fonts:** Inside tight line-heights, an inner 1px stroke can touch glyph descenders (`g`, `y`, `p`), while an outer 1px stroke can bleed into adjacent lines or get clipped by dirty-rect line redraws.
* **Terminal Mismatch:** Terminals have no subpixel borders. Trying to simulate borders in a TUI using Unicode box-drawing characters shifts character columns and breaks layout.

### Simpler Prototype Model
Use **solid background fills only** across all three frontends (no borders yet). Keep the `find.currentMatch` fill at ~40–45% alpha so syntax colors remain legible underneath, and accept that terminal frontends will invert foreground/background colors via reverse video.

---

## 3. Focus: Window Inactive Behavior

### Recommendation
**Keep all find highlights (`find.match` and `find.currentMatch`) completely unchanged when the editor window loses focus.** Let only the OS selection and caret dim or hide according to standard platform conventions.

### What Users Expect with Two Editor Windows
When a user places two Bred4 windows side-by-side (or a Bred4 window next to a browser, terminal, or documentation window):
1. **Cross-window reference:** Users frequently search for a symbol in Window A, then click into Window B to write code referencing that symbol. If Window A's find highlights dim or vanish on blur, the user loses their visual anchor in Window A right when they need to read it.
2. **Focus-follows-mouse / floating panels:** If the find/replace widget or an external tool briefly takes focus, flickering or dimming the editor's search matches feels unstable and distracts the eye.
3. **Distinguishing the active window:** The OS title bar, active caret blink, and dimmed OS selection color already communicate which window has keyboard focus. Keeping `find.currentMatch` at full strength preserves spatial memory without falsely implying keyboard focus (because `find.currentMatch` uses an amber/find hue rather than the blue/accent OS selection color).

### Failure Modes
* **Dimming on Blur:** Causes "Where did my match go?" disorientation whenever the user clicks into another window to copy text or check docs.
* **Hiding Non-Current Matches on Blur:** Breaks visual context (e.g., seeing all occurrences of a variable in a function while editing another pane).
* **Keeping Selection Active on Blur:** If you rely on selection color for the current match and force selection to stay bright when unfocused, users cannot tell which window will receive `Ctrl+V` / `Cmd+V`.

### Simpler Prototype Model
Do not wire any `windowDidResignKey` / `WM_KILLFOCUS` / terminal focus-out events into the search highlight renderer. Treat search highlights as static document annotations while the find panel is open.

---

## 4. High Contrast and Monochrome (Including Terminal)

### Recommendation
**Use non-color structural differentiation paired with system high-contrast semantic colors rather than custom alpha-blended palettes.**

Alpha blending fails in High Contrast and 16-color terminal modes because intermediate shades collapse into either pure background or pure foreground, making text unreadable.

#### Frontend Mapping
* **Windows High Contrast (`SystemParameters.HighContrast`):**
  * **Current Match:** Fill with `COLOR_HIGHLIGHT` + `COLOR_HIGHLIGHTTEXT` foreground override, plus a 1px solid border in `COLOR_WINDOWTEXT`.
  * **Other Matches:** Transparent fill (`COLOR_WINDOW`) with a **1px solid or dotted border** in `COLOR_HIGHLIGHT` (or `COLOR_WINDOWTEXT`). Do not use alpha fills.
* **macOS Increase Contrast (`NSWorkspace.accessibilityDisplayShouldIncreaseContrast`):**
  * **Current Match:** High-opacity accent fill + 1.5px solid border in `NSColor.labelColor`.
  * **Other Matches:** 1px solid border in `NSColor.secondaryLabelColor` with a very light (<10%) or zero fill.
* **Terminal Frontend (16 / 256-Color & Monochrome):**
  * **Current Match:** `REVERSE` video attribute (`\e[7m`) — guarantees 100% legibility on every monochrome, 16-color, and 256-color terminal regardless of user palette.
  * **Other Matches:** `UNDERLINE` attribute (`\e[4m`) or a distinct ANSI background index (e.g., ANSI 256 color `238` on dark / `254` on light) with fallback to `UNDERLINE` when `TERM` reports <= 16 colors.

### Failure Modes
* **Alpha-Blended Fills in High Contrast:** A 30% yellow overlay on a pure black (`#000000`) Windows High Contrast theme turns dark olive, reducing contrast against white text below WCAG AA/AAA thresholds and violating user accessibility overrides.
* **Foreground Syntax Preservation in 16-Color Terminals:** Forcing an ANSI background color (like yellow `43m`) while keeping syntax foreground colors (like bright cyan `96m` or white `97m`) produces illegible white-on-yellow text.
* **Underline Collisions in Code:** Using underlines for *all* matches in a terminal can obscure underscore characters (`_`) in `snake_case` identifiers if the terminal's underline sits on the baseline. Pairing `UNDERLINE` with `BOLD` (`\e[1;4m`) or using distinct background cells where 256-color is available mitigates this.

### Simpler Prototype Model
* **GUI High Contrast:** Invert foreground/background using system selection colors for `find.currentMatch`, and draw a **1px border with no fill** for `find.match`.
* **Terminal (All Modes):** Use **`REVERSE` (`\e[7m`)** for `find.currentMatch` and **`UNDERLINE` (`\e[4m`)** for `find.match`. This requires zero color-palette detection, works on 1-bit monochrome terminals, and preserves zero UI state.
