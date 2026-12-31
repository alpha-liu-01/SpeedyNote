# What the new UI has to replace

> Part of the [2.0 rework docs](README.md). This is the first half of
> [U0](04_UI_AND_PLATFORM.md#8-sub-phases): every part of today's UI, and what happens to it.
> Mockups follow from it.
>
> **Status:** the *Today* column comes from the code (alpha1). In *Direction*, **bold** is
> decided by the maintainer and everything else was a proposal. **Decided for beta1 (Dec 2026):** where
> *Decision* is empty, *Direction* counts, with the changes in [§6](#6-decided-for-beta1-dec-2026).
> The new UI covers the list, and the old one was deleted on December 30, 2026.

Most of this is about replacing, not removing: what people can do stays, how they do it changes.

---

## 1. On the canvas

| Part | Today | Problem | Direction | Decision |
|---|---|---|---|---|
| Action bars | A bar at the left edge of the canvas for the lasso, one for objects (up to 14 buttons), one for pages | Far from what it acts on, icons nobody can guess, covers the page | A small menu next to the selection, with the few common actions and "more". Pages get their own place (§3). | **Replace** (how: I ran out of ideas. Maybe combine the sidebar tabs and these action bar buttons into 1 bar? But I still think certain features, like search should be positioned somewhere more accessible.) |
| Annotations (`LinkObject`) | One class for highlights, link icons and notes, each with exactly three "slots" for a position, URL or note | You have to understand slots before you can use it. Three is arbitrary. | See §2 | **Replace** (how: REMOVE LINKOBJECT COPY. As I said below, stylus hovering might be something to make use of. I might need more brainstorming on that. Leading it to another position in the viewport is definitely a good idea to keep. We might also be able to get some kind of mind map layout that brings the user to different positions of the viewport (?)) |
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

**Decided, and built for beta1:**
- **A note opens where it belongs:** tap a highlight or a note icon, and a card appears next to
  it. Pinned, it stays beside the page while you write. On a phone it is a bottom sheet.
- **An annotation has a list of things attached to it**, instead of three slots: notes, links,
  places in the notebook. With one of them, a tap opens it directly.
- **Notes are found** by the search of the notebook, not in a sidebar of their own.

The list lies where the three slots were ([FORMAT_V4.md](../FORMAT_V4.md)), so notebooks of 1.x stay as
they are.

## 3. Around the canvas

| Part | Today | Problem | Direction | Decision |
|---|---|---|---|---|
| Navigation bar | Launcher, sidebar, file name, save, new, export/share, notes, fullscreen, menu | A full row for rarely used things | Merge with the tabs. "Save" goes once autosave is there. |"Save" goes, Ctrl+S stays. **"Rename", "Move to..." and, on computers, "Save a copy..." instead of "Save As..."** (Dec 2026, [F11](08_FEATURES.md#2-new-features)) |
| Tab bar | Tabs per pane, "Split", "Merge" | Takes a third row | One row with the above; panes by dragging a tab (F4) | **Each side has its tabs above it.** With the pens at the edge and on phones, a sign with its name (Dec 2026) |
| Toolbar | Drawing tools, a second page behind "More tools", undo/redo, touch mode, straight line | Fixed strip, two pages | Floating tool tray, order chosen by the user | |
| Subtoolbars | Colour and size presets per tool; click again to edit | "Click again to edit" is hidden | Colours and sizes in the tray, long press to edit. We might not be able to keep the Qt color panel on certain platforms, like Android. | |
| Eraser | Four modes on a subtoolbar | — | Keep the modes, simplify the choice | |
| OCR subtoolbar | Scan page or all, automatic, show text, confidence, snap to grid | Seven switches for one job | Automatic by default; the rest in the settings of the notebook | |
| Touch mode button | Off, vertical only, full | — | Quick settings | |
| Left sidebar | Layers, pages, outline as tabs | Fixed place | Pages and outline in one overview; layers as a panel. Either side (F4). In mobile layouts, the sidebar may take the lower 60% of the screen. | |
| PDF search bar | Bar over the canvas | — | Keep, and search notes, ink and PDF together | |

**Decided from the first mockups (Dec 2026):**
- **Two layouts for writing, and the user can switch:** *tabs and tray* (one row with the tabs, a floating tool tray, a sidebar
  that can stay open) and *pens at the edge* (the page has the whole screen). They share everything else.
- **Phones always get *pens at the edge*.** A typical one is only 800 × 360 logical pixels in landscape.
  Upright (360 × 800), the pens stand along the lower edge, and everything that opens slides up from below.
- **The sidebar opens on the side away from the writing hand**, because hand and wrist lie on the screen. So do the
  pens: the free hand uses both. One setting says which hand writes.
- **Three styles**, one per platform by default, and users can add their own ([04 §3](04_UI_AND_PLATFORM.md#styles)).
- **Hovering with the pen opens notes.** Tapping does too, for fingers and for pens that can't hover.

## 4. Outside the notebook

| Part | Today | Problem | Direction | Decision |
|---|---|---|---|---|
| Launcher | A window of its own; Timeline, Starred with folders, Search | Second window; folders only under "Starred" (#381) | A page in the one window, folders as the main structure |**Folders at the side** (Dec 2026): recent, all, starred and the folder tree at the side, notebooks beside them; on a phone a bar at the bottom. The folder tree is the one on disk ([F11](08_FEATURES.md#2-new-features)) |
| Settings | 8 tabs: Page, Tools, Shortcuts, Theme, Language, Stylus, Storage, About | Overlapping, desktop layout | About five pages: Pen and touch, Canvas, Appearance, Notebooks and sync, About. With search. |**A page of its own** (Dec 2026), six parts: pen and touch, appearance, new notebooks, notebooks, keyboard, about. With search. Changes apply at once. On a phone the list first, then the part |
| Notebook settings | Dialog | — | A sheet | |
| History (new in alpha2) | Dialog: versions of a page or the notebook, with preview | — | A sheet | |
| Dialogs for batch export, import, copying pages | A window each | — | Sheets ([04 §6](04_UI_AND_PLATFORM.md#6-one-window)) | |
| Keyboard shortcuts | About 90, all adjustable | — | Keep | |
| Debug displays (F10, F12) | Overlays | — | Keep, bug reports need it | |

## 5. Not in the list yet

Add what bothers you, even without an idea for a better way. A problem is enough for a mockup.

1. Potrait and landscape UI layouts. On cellphones it's literally impossible to have some panel at half the width. In these cases, having something sliding up from the bottom (like the iOS 7 control center) might be a better UX. If a feature doesn't fit such layouts, go fullscreen instead. 
So 2 UI layouts in 1.

2. Stylus hovering has a huge potential. Now it's definitely not used enough. 

3. Text inputs need a more straightfoward UX, especially on mobile devices. 

4. ... it takes... time to crank more ideas out of my brain. 

## 6. Decided for beta1 (Dec 2026)

- **Annotations:** a sign or highlight with a list of notes, links and places, as many as you like. A tap on one with a single thing opens
  it directly; otherwise a card shows them. The card can be pinned beside the page.
- **No sidebar and no list for notes.** Search, marks on the scroll bar and signs on the thumbnails lead to them.
- **Straight line and shapes** are one tool. **Text** is always in sight, also on phones.
- **Pens:** one list of finished pens for both layouts. The user chooses the order of the tray.
- **Pages:** several can be chosen in the overview to move, copy, delete or export them, and all of it can be undone.
- **Start:** what was open last time is there again, without a question.
- **Launcher:** colour marks with names instead of the star; deleted notebooks can be brought back ([F11](08_FEATURES.md#2-new-features)).
- **The old UI is deleted** before beta1 comes out.
