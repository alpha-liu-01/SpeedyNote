# What the new UI has to replace

> Part of the [2.0 rework docs](README.md). This is the first half of
> [U0](04_UI_AND_PLATFORM.md#8-sub-phases): every part of today's UI, and what happens to it.
> Mockups follow from it.
>
> **Status:** the *Today* column comes from the code (alpha1). In *Direction*, **bold** is
> decided by the maintainer and everything else is a proposal. An empty *Decision* is open:
> *keep*, *change*, *replace* or *drop*.

Most of this is about replacing, not removing: what people can do stays, how they do it changes.

---

## 1. On the canvas

| Part | Today | Problem | Direction | Decision |
|---|---|---|---|---|
| Action bars | A bar at the left edge of the canvas for the lasso, one for objects (up to 14 buttons), one for pages | Far from what it acts on, icons nobody can guess, covers the page | A small menu next to the selection, with the few common actions and "more". Pages get their own place (§3). | **Replace** (how: open) |
| Annotations (`LinkObject`) | One class for highlights, link icons and notes, each with exactly three "slots" for a position, URL or note | You have to understand slots before you can use it. Three is arbitrary. | See §2 | **Replace** (how: open) |
| Bar for a selected annotation | Colour, description, three slot buttons, "Adjust" | Same | Part of §2 | |
| Text boxes | Markdown source editor and a format bar | [F8](08_FEATURES.md#2-new-features) | Edit rich text right on the page | **Replace** |
| Object modes | Separate "add" and "select" modes for images, text and links | Modes are easy to lose track of | Insert once, then back to selecting | |
| Object order | "Affinity" (which ink layer an object belongs to) and order within it, on six shortcuts | Two concepts that most people take for one | One "forward / back". Affinity becomes "move to layer". | |
| Scroll bars with markers | Own floating bars, dockable to either side | — | Keep | |
| Page wheel | Wheel picker in the page action bar | Goes with the action bar | Page indicator that opens the page overview | |

## 2. Notes and annotations

The right sidebar shows Markdown notes as a tree: page, annotation, note. **It is replaced or
removed:** reading there is awkward, above all on 4:3 tablets and upright, where it takes the
width that the page needs.

**A proposal to discuss, not a decision:**
- **A note opens where it belongs:** tap a highlight or a note icon, and a card appears next to
  it. It can be moved, and pinned to stay open while you write. On a phone it is a bottom sheet.
- **An annotation has a list of things attached to it**, instead of three slots: notes, links,
  places in the notebook. With one of them, a tap opens it directly.
- **Finding notes** happens in one overview for the notebook, together with the outline and
  search, not in a sidebar of its own.

**This can wait for the mockups.** The three slots are part of the file format, but what replaces
them can be a new object type, added at any time after
[format v4](06_SYNC.md#2-phase-s1-a-sync-safe-bundle-format-v4).

## 3. Around the canvas

| Part | Today | Problem | Direction | Decision |
|---|---|---|---|---|
| Navigation bar | Launcher, sidebar, file name, save, new, export/share, notes, fullscreen, menu | A full row for rarely used things | Merge with the tabs. "Save" goes once autosave is there. | |
| Tab bar | Tabs per pane, "Split", "Merge" | Takes a third row | One row with the above; panes by dragging a tab (F4) | |
| Toolbar | Drawing tools, a second page behind "More tools", undo/redo, touch mode, straight line | Fixed strip, two pages | Floating tool tray, order chosen by the user | |
| Subtoolbars | Colour and size presets per tool; click again to edit | "Click again to edit" is hidden | Colours and sizes in the tray, long press to edit | |
| Eraser | Four modes on a subtoolbar | — | Keep the modes, simplify the choice | |
| OCR subtoolbar | Scan page or all, automatic, show text, confidence, snap to grid | Seven switches for one job | Automatic by default; the rest in the settings of the notebook | |
| Touch mode button | Off, vertical only, full | — | Quick settings | |
| Left sidebar | Layers, pages, outline as tabs | Fixed place | Pages and outline in one overview; layers as a panel. Either side (F4). | |
| PDF search bar | Bar over the canvas | — | Keep, and search notes, ink and PDF together | |

## 4. Outside the notebook

| Part | Today | Problem | Direction | Decision |
|---|---|---|---|---|
| Launcher | A window of its own; Timeline, Starred with folders, Search | Second window; folders only under "Starred" (#381) | A page in the one window, folders as the main structure | |
| Settings | 13 tabs: Features, Button Mapping, Keyboard Shortcuts, Mouse Dial Control, Page, Tools, Shortcuts, Theme, About, Cache, Language, Stylus, Compatibility | Too many, overlapping, desktop layout | About five pages: Pen and touch, Canvas, Appearance, Notebooks and sync, About. With search. | |
| Mouse Dial, Button Mapping | Two tabs | Who still uses them? | Merge into Shortcuts, or drop | |
| Notebook settings | Dialog | — | A sheet | |
| History (new in alpha2) | Dialog: versions of a page or the notebook, with preview | — | A sheet | |
| Dialogs for batch export, import, copying pages | A window each | — | Sheets ([04 §6](04_UI_AND_PLATFORM.md#6-one-window)) | |
| Keyboard shortcuts | About 90, all adjustable | — | Keep | |
| Debug displays (F10, F12) | Overlays | — | Keep, bug reports need it | |

## 5. Not in the list yet

Add what bothers you, even without an idea for a better way. A problem is enough for a mockup.
