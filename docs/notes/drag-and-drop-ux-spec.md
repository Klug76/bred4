# Drag-and-Drop UX Specification for a Single-Document Windows Text Editor

## Overview & Core Recommendations

For a single-document (SDI) Windows 10/11 text editor (one document per window and process, no tabs), multi-file and same-file drag-and-drop interactions should follow native Windows shell conventions and modern editor mental models:

* **Multi-File Drops:** Use a simple **"Open *N* files?"** confirmation dialog (rather than a complex checkbox filter) for large batches, and open dropped files in **new windows** rather than overwriting the active document.
* **Same-File Drops:** Treat dropping an already-open file onto its own window as a **"focus and sync"** action rather than a forced reload:
  * **Clean & unchanged on disk:** No-op (just focus the window).
  * **Clean & modified on disk:** Reload from disk (respecting the user's disk-change policy).
  * **Dirty buffer:** Protect unsaved edits without showing a destructive `Save / Don't Save / Cancel` prompt.

---

## Part 1: Multi-File Drag-and-Drop Design

### 1. Modal Patterns vs. Modern Editors
Because almost all modern text editors use a Multi-Document Interface (tabs), they open all dropped files immediately without prompting. Single-document (SDI) apps face a unique process-spawning cost, where a confirmation dialog is appropriate—though a **simple confirmation dialog** is much more standard than a checkbox filter.

* **Tabbed Editors (Windows 11 Notepad, Notepad++, Sublime Text, VS Code, Kate, UltraEdit):** All of these open every dropped file immediately into new tabs within the existing window without a filter modal. (Classic single-document Win32 Notepad ignored all files after the first).
* **SDI / Multi-Window Apps (Classic MS Paint, WordPad, IrfanView, Windows Photo Viewer):** When users select multiple files in File Explorer and press **Enter** or drag them onto a multi-window app, Windows Explorer triggers a system warning if the selection exceeds **15 files** (*"Are you sure you want to open these X files? Opening too many files at once can slow down your computer."*).
* **Verdict on a Checkbox Modal:** A checkbox modal is acceptable only if target users frequently drag mixed folders/selections and need to cherry-pick. For most users, a standard `TaskDialog` (`"Open 12 files in new windows? [Open All] [Cancel]"`) is faster, cleaner, and matches Windows shell conventions.

### 2. Replacing the Current Document vs. New Windows
> **Flagged Rule Conflict:** Replacing the current document with File #1 while opening Files #2 and #3 in new windows is **inconsistent and surprising**.

* **Why it surprises users:** Dragging *1* file implies loading into the target window. Dragging *multiple* files shifts the mental model to a batch operation. Mixing "replace in-place" for item 1 with "spawn new window" for items 2+ breaks spatial predictability—especially because the order of `HDROP` files from Explorer depends on which file the user's cursor grabbed during the drag, not alphabetical order.
* **Recommended Behavior:**
  * **1 file dropped:** Replace the current document (prompting to save if dirty). *Exception:* If the current window is completely blank and untitled, open in place.
  * **2+ files dropped:** If the current window is **blank and untitled**, load File #1 into it and open Files #2..N in new windows. If the current window **already holds a document** (clean or dirty), leave it completely untouched and open **all** dropped files in new windows.

### 3. Thresholds (≤3 Immediate, >16 Confirm, >32 Refuse)
> **Flagged Rule Conflict:** A hard refusal at 32 files violates Windows UX guidelines; these thresholds are arbitrary and overly punitive.

* **Published Guidance:** Neither Microsoft Fluent/WinUI guidelines, GNOME HIG, nor Apple HIG define numeric thresholds for drag-and-drop batching. However, the **Windows Shell (File Explorer)** sets a well-known precedent by allowing up to **15 items** to open immediately and showing a confirmation warning at **16+ items**.
* **Why Hard Refusal at 32 is Bad UX:** Blocking an explicit user action with a dead-end error (*"Too many files, nothing opened"*) feels broken. If a user wants to open 35 small log files, the app should warn rather than forbid.
* **Recommended Thresholds:**
  * **1–5 files:** Open immediately without prompting.
  * **6–15 files:** Open immediately (or show a simple confirmation if process startup is heavy).
  * **16+ files:** Show a **soft warning/confirmation** aligned with Windows Explorer (*"You are about to open 35 files in separate windows. This may slow down your system. [Open All] [Cancel]"*). Never hard-refuse unless hitting an OS-level handle or memory failure.

### 4. Checkbox Default Selection ("First 3 Checked, Rest Unchecked")
> **Flagged Rule Conflict:** Partially pre-checking a user's explicit selection violates the **Principle of Least Astonishment** and causes silent partial opens.

* **The Problem:** If a user carefully Ctrl-clicks 6 files in Explorer and drags them over, they intend to open all 6. If a modal pops up with only 3 checked and the user hits `Enter`, half their files silently fail to open—and which 3 were picked is arbitrary based on cursor grab order.
* **Recommended Default:** If keeping a checkbox list, **check all files by default**. The user already performed selection in Explorer; the modal's role is safety confirmation and optional deselection.

### 5. Recent Files Semantics for Batch Opens
> **Flagged Rule Conflict:** Only adding File #1 or requiring a Save to enter the Recent list breaks Windows MRU (Most Recently Used) expectations.

* **Established Convention:** Across Windows (and enforced by Windows Jump Lists via `SHAddToRecentDocs`), **"Recent Files" means "Recently Opened or Saved,"** not "Recently Modified." Users frequently open logs or configs just to read them and expect to find them in the Recent menu later.
* **Recommended Behavior:** Add **all** opened files to the Recent list (capped at the 16-item limit). Pushing older items off the 16-item MRU stack during a large batch open is expected behavior.

### 6. Accessibility & Keyboard Expectations (Checkbox Modal)
If implementing a checkbox list modal on Windows (Win32, WPF, or WinUI), adhere to standard Windows UI Automation (UIA) and keyboard rules:

* **Initial Focus:** Place focus on the **first item in the checkbox list** (not Cancel or Select All) so keyboard users can immediately inspect or toggle items.
* **Keyboard Bindings:**
  * `Up` / `Down` arrows: Move selection highlight through the list.
  * `Space`: Toggle the checked state of the focused list item.
  * `Enter`: Trigger the primary default button (**Open**), regardless of whether focus is inside the list or on a button.
  * `Esc`: Trigger **Cancel** and close the modal without opening anything.
  * `Ctrl+A`: Select/check all items in the list.
* **Screen Reader Semantics (Narrator / NVDA):**
  * Give the list control an explicit accessible name (e.g., *"Files to open"*).
  * Expose the `Toggle` pattern (checked/unchecked) on each row alongside the filename, plus a tooltip or secondary description with the full file path to distinguish identically named files in different folders.
  * Dynamically update the primary button label with the live count—e.g., **`Open (4)`**—and disable it when `0` items are checked.

---

## Part 2: Dropping an Already-Open File onto the Same Window

### 1. Best Behavior Split by State
* **a. Clean buffer, file unchanged on disk:** **No-op (just focus the window).** Re-reading from disk on large files needlessly resets scroll position, selection, and undo history. Focusing the window confirms the drop was received.
* **b. Clean buffer, file changed on disk:** **Reload from disk** (respecting the existing "file changed on disk" user policy, or showing a brief status/toast *"Reloaded from disk"*). When the file on disk has changed, dragging it onto the window is an intentional gesture to pull the latest version.
* **c. Dirty buffer:** **Do not use the standard `Save / Don't Save / Cancel` prompt.** Use a non-blocking banner/toast (*"File has unsaved changes. [Reload from disk]"*) or a dedicated reload confirmation (`Reload / Keep Current`).

### 2. Mental Model: "Focus/Ensure Open" vs. "Reload"
Users rarely drag a file from Explorer onto its own window as a shortcut for `File > Reload`. Same-file drops typically occur accidentally when dragging a file without realizing it is already open behind Explorer, or when dragging a group of files.

* Because the user's intent is *"open this file,"* making it a **no-op when clean and unchanged** satisfies their goal while preserving scroll/cursor state.
* When dirty, treating it as a **safe no-op with a non-blocking notice** prevents accidental data loss.

### 3. Dirty Buffer Interaction
> **Flagged Rule Conflict:** Showing `Save / Don't Save / Cancel` when dropping the *same* file is confusing and contradicts user expectations.

* **Why `Save / Don't Save / Cancel` is broken here:** That dialog asks *"Do you want to save changes to Foo.txt before closing it?"* Clicking **Save** writes the file to disk and immediately re-reads the exact same content—wiping the undo stack for zero net change. Clicking **Don't Save** discards unsaved edits to reload the older disk version, which is destructive on an accidental drop.
* **Recommended UX for Dirty Buffer:** Focus the window, keep the dirty buffer intact, and show either:
  1. A non-blocking toast/infobar: *"This file is already open with unsaved changes. [Reload from disk]"* (safest), **or**
  2. A clear two-button dialog: *"Discard unsaved changes and reload from disk? [Reload] [Keep Editing]"*.

### 4. Recent Files List on a No-Op Same-File Drop
* **Do not bump the file to the top of Recent Files** if nothing was opened or saved. Dragging an already-open file back onto its existing window is window-switching, not a new `Open` or `Save` event.
* **Exception:** Bump it to the top only if the drop actually triggered a **reload from disk** (state 1b or confirmed 1c).

### 5. Multi-File Drop (2+ Files) Including the Targeted Window's File
* **Focus the targeted window (applying state rules 1a–1c), open the remaining *N−1* files in new windows, and open no duplicate.**
* Opening a second editable window of the exact same file violates the single-instance-per-file invariant and creates overwrite hazards.
* **Execution order:**
  1. Spawn new windows for all dropped files *not* currently open anywhere.
  2. Focus any other existing windows that matched dropped files.
  3. Keep/bring the targeted window focused (applying rules 1a–1c) so all *N* files are accounted for without duplicates.

### 6. Desktop Editor Precedents

| Application | Dropping Same File (Clean) | Dropping Same File (Dirty) |
| :--- | :--- | :--- |
| **Windows 11 Notepad** | Focuses the existing tab; no reload, no prompt. | Focuses the existing tab; preserves unsaved edits without prompting. |
| **Notepad++** | Focuses the existing tab (no-op unless file changed on disk, triggering file-status auto-detection). | Focuses the existing tab; dirty buffer is completely untouched. |
| **VS Code** | Focuses the existing editor tab; preserves cursor, scroll, and undo history. | Focuses the existing editor tab; preserves dirty state and undo stack. |
| **Sublime Text** | Focuses the existing view; preserves selection and scroll position. | Focuses the existing view; dirty buffer untouched. |
| **Kate / gedit** | Focuses the existing document tab; does not reset undo history. | Focuses the existing document tab; preserves unsaved changes. |
| **Windows Shell (WordPad / Paint)** | Legacy Win32 SDI apps naively run `FileOpen` and replace the buffer unless path equality is checked. | Legacy Win32 SDI apps trigger `Save / Don't Save / Cancel`—widely recognized as a legacy quirk rather than intentional UX. |
