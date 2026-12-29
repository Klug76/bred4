# Bred4: coloring the current find match

## Verdict

Don’t use the selection color to mean “current match”. They answer different questions: the current match is what Find/Replace is pointing at, and the selection is what typing or copying will affect. These coincide right after a search and diverge as soon as the user clicks elsewhere.

**Give the current match its own stronger fill and an outline.** Keep drawing the real selection, and draw the current outline above it.

| Layer (bottom to top) | Content |
|---|---|
| 1 | Editor and current-line background |
| 2 | Other matches: quiet fill |
| 3 | Current match: stronger fill |
| 4 | Selection |
| 5 | Current match: outline |
| 6 | Text, emoji, caret |

The only state is one optional `current_match` range. It needs no new mode.

## 1. Emphasis

**Recommendation:** use three separate roles: `find`, `find_current` and `selection`.

**Failure modes of the present model, once the current match is not selected:**

- It looks like a selection, but typing, Ctrl+C or Delete act somewhere else.
- There appear to be two selections: the old match and whatever the user selects next.
- An inactive or subtle OS selection color may be hardly distinguishable from the dim find fill.
- A theme’s selection color is chosen to look good as a selection. Nothing guarantees that it contrasts with your find color.

**Failure modes of the recommendation:**

- While selected, an opaque selection hides the current fill. The outline on top is what preserves identity, including after Ctrl+A.
- A stale `current_match` can make Replace change unexpected text. **Replace should act on exactly the outlined range.** After an edit, either remap the range correctly or clear it.
- “Find next” after a click elsewhere needs one rule. I would search from the caret and move the marker to the result.

**Prototype:** the layers above, with fixed light and dark values. Clear `current_match` on any document edit, then set it again on the next search or replace. Clear all highlights when the panel closes.

## 2. Encoding

**Recommendation:** fill plus a closed 1 DIP outline for the current match, and fill only for the others.

| Encoding | Strength | Weakness |
|---|---|---|
| Fill only | Easy to find over large areas | Relies on color; selection can cover it |
| Outline only | Preserves syntax colors | Easy to miss, especially around busy glyphs or emoji |
| Underline | Cheap, native to terminals | Collides with descenders, links, spelling marks and IME composition |
| Fill + outline | Visible by area and by shape | One more draw pass |

Starting colors, which you should test against every syntax token color in your themes:

| Role | Light | Dark |
|---|---|---|
| Other match | `#FFF0B3` | `#4A421F` |
| Current fill | `#FFC266` | `#6B4A00` |
| Current outline | `#8A4B00` | `#FFB84D` |

Aim for at least 4.5:1 between text and fill, and 3:1 between the outline and the editor background. Orange or yellow tokens are the likely trouble spots.

**Geometry cases:**

- **Wrapped and multi-line:** box each visual fragment separately. Joining them into one polygon isn’t worth it yet.
- **Mixed-direction text:** one logical match may need several rectangles.
- **Matched newline:** show a half-cell stub at the end of the line.
- **Zero-width match, if you support it:** show a 2 DIP vertical bar.
- **Emoji and clusters:** size the box from the layout line and cluster bounds, and don’t try to tint the glyph. Keep the outline inside the rectangle and snap it to device pixels.
- **Adjacent matches:** quiet fills merge. The current outline still separates the current one.

Share the rectangle roles and draw order between Windows and macOS. The terminal shares only the roles.

### Terminal

| Role | 16/256 colors | Monochrome |
|---|---|---|
| Other match | Underline | Underline |
| Current match | Black on yellow or bright yellow | Reverse + bold + underline |
| Selection | Reverse | Reverse |

The current-match style should override selection on those cells. This gives up syntax color inside one match, which I think is a fair price.

- Reverse alone for the current match would make it look identical to selection.
- Terminal palettes can remap yellow and black, so test a few. Offer the monochrome styles automatically when color is unavailable.
- In monochrome, a large selection next to the current match still looks similar. Put the terminal cursor at the match start as an extra cue.
- Apply attributes to both cells of a wide character.

## 3. Focus

**Recommendation:** leave find highlights unchanged when the window is inactive. The selection can follow the normal inactive style.

Users often keep a match visible while reading or typing in another window, so fading it defeats the purpose. With two editor windows, each should keep its own result. The title bar, caret and selection style can show which window is active. This is a judgment about expected behavior, not something I have tested with users.

**Failure modes:**

- Two bright current matches could briefly suggest that both windows are active.
- Moving focus to the find panel must not dim anything.
- Split views need a decision about ownership. I would show the current outline only in the pane where the search runs.

**Prototype:** find colors never depend on focus.

## 4. High contrast and monochrome

**Recommendation:** use system colors, opaque paint and shape. Don’t blend your light or dark palette into high contrast.

| Role on Windows high contrast | Paint |
|---|---|
| Other match | 1 DIP outline in `COLOR_WINDOWTEXT` |
| Current match | `COLOR_HIGHLIGHT` fill, `COLOR_HIGHLIGHTTEXT` text, inset 2 DIP outline in `COLOR_HIGHLIGHTTEXT` |
| Selection | `COLOR_HIGHLIGHT` fill, `COLOR_HIGHLIGHTTEXT` text |

Where another match falls inside the selection, draw its outline in `COLOR_HIGHLIGHTTEXT`. Here the current outline distinguishes it from ordinary selected text. Syntax colors are lost inside highlighted runs, which is preferable to unreadable text.

On Windows, detect this with `SPI_GETHIGHCONTRAST` and refresh colors when system settings change. On macOS, Increase Contrast is not the same as a forced system palette: keep the fill-plus-outline model and strengthen it. `NSColor.findHighlightColor` is worth trying for the current fill, with dark text where needed.

**Failure modes:**

- Some system themes may make roles look alike, so the 2 DIP outline must remain.
- Color emoji ignore the text color. Check them against the highlight fill.
- Thick outlines can crowd diacritics and small fonts.

**Prototype:** follow the table with no blending and no separate high-contrast theme settings.

## Acceptance checks

1. Search, click elsewhere, and confirm that the current match and the selection are unmistakably different.
2. Select all: the current match is still identifiable.
3. Press Replace after moving the caret: only the outlined match changes.
4. Check light, dark, Windows high contrast and terminal monochrome.
5. Try adjacent matches, a wrapped match, a newline, emoji and combining marks.
6. Activate a second window: find highlights in the first stay the same.

If you have to cut something from the first prototype, keep the separate current-match role and its outline. Color tuning can come later.
