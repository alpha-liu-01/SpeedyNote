# Workstreams F and E: Features

> Part of the [2.0 rework docs](README.md). **F** is new features, **E** is improvements to
> existing ones. *When* each one comes is in the [roadmap](02_ROADMAP.md#3-phases); this
> document says *what* it is, what it needs first, and what is still open.
>
> Sizes as in the roadmap: S ≤ 1 week, M 1–3 weeks, L 3–6 weeks, XL more.

---

## 1. Overview

| ID | Feature | Needs first | Release | Size |
|---|---|---|---|---|
| F1 | Autosave and recovery | S1, N2 | alpha2 | M |
| F2 | One notebook in two views (#198) | N2, U7 | beta1 | M |
| F3 | Page layouts: horizontal, single page, fit width or page | — | alpha3 | M |
| F4 | Free arrangement of panes in the window | U7 | beta1: two; more in 2.1 | M–L |
| F5a | Page templates as files | S1 | 2.1 | M |
| F5b | Template fields with OCR, template editor | F5a, O2 | 2.1 | L |
| F6 | Shape tool | U1, S1 | beta1 | M |
| F7 | Laser pointer | U1 | alpha3 | S |
| F8 | New text tool, with formulas | S1, U4 | beta1 | L |
| F8b | Formulas as in LaTeX: `$$…$$` on its own line. **Built** | F8 | 2.0.0 | S |
| F9a | Notes from Xournal++ | S1 | 2.0.0 | S–M |
| F9 | Converters from other apps | S1 | 2.1+ | S–M each |
| F10 | Extensions | F5a, F9, N2 | 2.1+ | see §4 |
| F11 | One notes folder, real folders, "Move to" and "Save a copy" | F1, U7 | beta1 | M |
| F12 | Things beside the page | F8 | 2.1 | L |
| F13 | More room on a page | S1 | 2.0.0 | M |
| E1 | Complete PDF export | — | alpha2 | M |
| E2 | Stroke outlines | — | alpha2 | M |
| E3 | Dark mode rules | U2 | beta1 | S–M |
| E4 | Pen cursor, soft start | U1 | alpha3 | S |
| E5 | Finding your way on edgeless canvases | — | beta1 | S–M |
| E6 | Drop and paste images with any tool | U1 | beta1 | S |
| E7 | Draw with a finger | P1 | beta1 | M |

Sync (WebDAV, automatic) is workstream [S](06_SYNC.md). The mobile layout is
[U5](04_UI_AND_PLATFORM.md#5-adaptive-layout-replacing-ifdef-q_os_android).

## 2. New features

**F1 Autosave.** Today only Android and iOS save by themselves, when the app goes to the
background. On a desktop, a crash loses everything since the last save.
- Save a few seconds after the last stroke, and always when the window loses focus.
- It needs S1, because today each save rewrites the whole manifest, and N2, because saving
  must not block the pen. Writing happens on a worker thread from a snapshot.
- Notebooks that were never saved have a folder in the app's data and are in the launcher. *Until F11:* then
  they are in the notes folder from the start.
- Version history (S1) makes it safe: autosave must not turn a mistake into the only copy.

**F2 One notebook in two views.** Opening a notebook that is already open jumps to its tab.
Two things prevent a second view: `Document` can't announce changes, and each viewport has
its own undo history. N2 solves both.
- Shared: content, undo, loaded pages. Per view: position, zoom, selection.
- A page may only be unloaded when *no* view needs it.
- Undo always acts on the notebook, and scrolls to the change if it isn't visible.

**F3 Page layouts.** *Done in alpha3, except for the UI:* a column, a row (#330), one page at a time, two
side by side with the first one alone if wanted, from right to left, and "fit width" and "fit page"
that stay. The grid is the page overview of beta1. Finding a page doesn't depend on the number of pages.

*Added to beta1:* each view can hide layers of its own, for a problem sheet with the answers on
one side only. The notebook isn't changed by it. Pages have layers of their own, so there it goes
by the name: hidden on one page, a layer is hidden on all pages of that side, also on those that
are added later. With one view the eye in the list of layers is the notebook's again.

**F4 Panes.** `SplitViewManager` knows exactly a left and a right pane. Replace it by a
small tree of panes, so that they can be side by side or on top of each other. Sidebars dock
on either side. On Compact widths there is one pane, and two on top of each other at most.
*beta1:* two panes; more in 2.1.

**F5 Templates.** The paper is already data: `PageBackground` is a list of lines, shapes,
text and images that both canvases, the thumbnails and the PDF export draw. So a template
file is mostly that list, written down.
- **A template describes a finished page, without logic.** Text may contain placeholders
  such as `{{month}}`, and the page stores their values. Whatever calculates dates (a
  calendar generator, the template editor) is a separate tool. That keeps the format simple
  and opening a notebook safe.
- **The notebook keeps its own copy**, stored once however many pages use it. It must open
  on a device that doesn't have the template.
- **Fields (F5b)** are named rectangles, for example one per day. OCR reads each field by
  itself, which also helps recognition, and results can be found and exported by name
  (CSV, iCalendar).
- F5a ships with a few built-in templates (calendar, Cornell, to-do) made in this format. People add their own the way they add
  styles and fonts: with the button under Settings, Appearance, "Your fonts and styles" (built in January 2027, `OwnFiles`), or on a computer by hand in a folder of the app's data.

**F6 Shapes.** *Done:* line, arrow, rectangle, ellipse, triangle and polygon, pulled open or drawn by hand and held still
at the end. A shape stays editable: its corners, colour and width. Erasing a part of it turns it into ink, and undo brings it back.
It is stored as a stroke that knows which of its points are corners ([format](../FORMAT_V4.md#strokes)), not as an object of its own: so
older versions show it exactly, and layers, eraser, lasso, export and dark mode had nothing new to learn.

**F7 Laser pointer.** A trail that fades and is never saved, with pen, mouse or finger. As
long as the user goes on everything stays; 1.5 seconds after the last line it fades.

**F8 Text.** Text boxes use a Markdown source editor (`QMarkdownTextEdit`). People expect to
select a word and make it bold (#354), and Markdown can't express colours and sizes.
- One rich-text editor, on `QTextDocument`, which text boxes already use for their layout.
  You edit right on the page.
- The same editor for linked notes, so there is one text system instead of two. **Notes stay Markdown files**, and
  the editor offers only what Markdown can there: other programs can read them.
- **Formulas** in LaTeX, typed in the text between `$` signs and shown as a formula once the cursor has left. A bar with
  fractions, roots, sums and Greek letters for those without a keyboard. Drawn as shapes, also in the exported PDF.
- **F8b, formulas as people know them from LaTeX** (asked for by the community, Dec 2026). `$…$` stands in the line. `$$…$$` always gets
  a line of its own, large and centred, also in the middle of a sentence, and also typed over several lines (`$$`, Enter, the formula,
  Enter, `$$`). A formula higher than a line of the paper takes as many as it needs, also below another high one.
  **Built on December 31, 2026.** "On a line of its own" is a button in the formula bar and `Ctrl+Shift+M`. In lists and headings the
  formula gets a line inside the entry. An alignment set by hand wins over the middle. LaTeX pasted as plain text becomes formulas, too.
  In text boxes from beta1 a formula that already stands alone is centred now; one within a sentence stays there until that paragraph is edited.
- **Tap and type.** The text tool is always in sight, also on phones, and no rectangle has to be drawn first. On a phone,
  new notebooks are canvases without edges, so that text has its normal size; a page comes closer while typing.
- Text input on Android is the weakest point of Qt Widgets. Try it there **first**, as part of
  the toolkit gate (U0b).
- **The text stays on the page while you edit it.** Today the editor lies on top of the canvas:
  while scrolling or zooming the page moves and the text being edited stays where it was until
  the movement ends. The new editor moves, turns and scales with the page in every frame.

**F9a Notes from Xournal++.** *Decided Jan 2, 2027, for 2.0.0.* Many in the community come from there, so this one is part of the app
and not a separate program: "Open" takes a `.xopp` like a PDF, on phones and tablets too, and `speedynote import` takes a whole folder.
- A `.xopp` is compressed XML. Pages, layers, strokes with their pressure, highlighter, text, pictures, paper and the PDF behind it
  become what they are in SpeedyNote. Formulas become formulas that can be edited, if the file has their source.
- **The PDF isn't in the file**, only where it was. If it isn't found, the app asks for it, and the notes come in anyway.
- What can't be taken over (recordings, for example) is named, not left out silently. The `.xopp` is never changed.

**F9 Converters** from other apps. Separate programs in their own repository, so that they can be written in
any language and break without breaking the app.
- They don't write `.snb`. They write a small, documented **exchange format** (pages,
  strokes, images, text), and `speedynote import` turns it into a notebook. The internal
  format can then change without breaking them. The specification is part of alpha2. (That of the
  [internal format](../FORMAT_V4.md) is done.)
- **OneNote is harder.** Microsoft's web API can return a page's ink as InkML, but that
  needs a Microsoft account and an app registration. Try it with real notebooks before
  promising anything.

**F11 Where notebooks are.** *Decided Dec 2026.* With autosave nobody has to save any more, so nobody is asked
for a place either. Today a new notebook stays hidden in the app's data until it gets a name, and sync
never sees it.
- **One notes folder.** `Documents/SpeedyNote` on computers, the app's own storage on mobile. A new notebook is there from
  the first change on, under a name such as "Untitled 2". An empty one leaves nothing behind, as today.
- **On computers, more folders can be added**, for example one that Syncthing shares, or one on an external drive.
  On mobile, other folders come with A9b and I3 (2.1, [07](07_PLATFORMS.md)).
- **The folders in the launcher are the folders on disk.** Today they are only labels for starred notebooks, and
  another device doesn't get them. The star stays, as a mark.
- **Sync is a setting of a folder**, not a second kind of folder ([06 §4](06_SYNC.md#for-the-app-200)). Nobody has to
  know whether a notebook is in the "save" or in the "sync" folder.
- **Two commands instead of "Save As...":**

| Command | What it does | Where |
|---|---|---|
| **Rename**, **Move to...** | The same notebook with another name or in another folder. Its history moves along. | Everywhere |
| **Save a copy...** | A separate notebook with an identity of its own, in any place. You keep writing in the original (today: in the copy). | Computers. On mobile, export and share do this. |

- Ctrl+S stays as "save now"; Ctrl+Shift+S becomes "Save a copy...".
- **Notebooks in other places** can be opened, and are saved where they are. They aren't synced; the app offers to
  move them.
- **Nothing is moved without asking.** Notebooks from before 2.0 stay where they are, and the app offers to move them.
- **Folders for starred notebooks** become real folders when their notebooks are moved. Those that aren't moved keep
  theirs as a heading, but no new ones can be made.
- **Colour marks instead of the star:** seven colours that can have names ("exam"), several for one notebook, stored in the
  notebook. The star becomes the yellow one.
- **Deleting** moves a notebook to the system's recycle bin; on Android and iPad to "Deleted" in the launcher, for 30 days.
- **A PDF that is opened** from *Downloads* gets a copy next to the notebook, so that it isn't lost and can be synced.

**F12 Beside the page.** Annotations use this space from beta1 on: a pinned card stays next to the page, at the height of its
highlight. Later, pictures, text, ink and pieces of other pages can lie there too, like on a desk around the paper. *Open:* what
happens to them with two pages side by side, on a phone and in the exported PDF.

**F13 More room on a page.** *Decided Jan 2, 2027, for 2.0.0.* Textbooks leave little room for notes. A page can get empty space beside
the PDF: to the right, or to the left for those who write with the left hand. For one page or for all of the notebook.
- **The PDF keeps its size and place, and so does everything written on it.** Only the paper around it grows. Ink isn't moved, so undo is
  simple, and sync doesn't see every stroke as changed.
- **It needs a field in format v4.** Today a PDF is stretched to the width of its page, so a wider page alone would only make the PDF
  larger. The field has to be in v4 before it becomes final, or an older 2.x would show such pages wrongly.
- Everything that knows where a PDF lies has to know it: both canvases, search, links, selecting text, thumbnails, reading of handwriting and the
  export. The exported page is as large as the page in the app.
- Making it smaller again never deletes ink: the page doesn't get narrower than what is written on it.
- How it looks and where the button is: mockups first.

## 3. Improvements to existing features

**E1 PDF export.** *Done:* text boxes and all other objects are exported (#383). They draw
themselves into the PDF with the same code as on the screen, so later tools (F6, F8) are exported
without changing the exporter. Exports that other programs show as an empty page (#393) were a
decimal comma, on Linux systems in German, French and other languages. Edgeless notebooks (#398)
become one page at full size. A canvas larger than 200 × 200 inches, which not every viewer can open,
becomes an overview and sheets of paper named like on a map (A1, B1, …), with links to the neighbours.
Everything stays vector, and each part of the canvas is in the file once, however many sheets show it.

**E2 Stroke outlines.** *Done:* a stroke is what a round brush covers, also at sharp turns, where the
pressure jumps, and at both ends. Both canvases and the PDF export take the shape from one place
(`StrokeOutline`). The dots at the start of a stroke (#349) most likely come from the mouse click that
Windows makes of a pen tap, with full pressure; it is ignored now. *Still to do:* a check of
#349 with a pen on Windows.

**E3 Dark mode rules.** *Decided Dec 2026:* dark is only a way of showing a page; the file, exports and prints stay as they are.
Light paper is shown dark, and ink, text and PDF pages on it get the opposite lightness with the same colour. Dark paper and photos
stay. **What you pick is what you see:** the palette shows colours as they look on the page, and the file stores the partner for
light paper. Turning the lightness around twice gives the same colour again, so nothing is lost. *Done.* See-through ink (markers) keeps its
colour. A notebook can say "always as on paper". On pages of PDFs that were written on in the dark before, ink stays as it is.

**E4 Pen settings.** A dot instead of an arrow as the cursor (#361), and a soft start for strokes that begin too thick (a switch, off by default).
**No pressure curve** (#396, decided Dec 2026): tablet drivers have one, and StylusCtrl on Android.

**E5 Edgeless canvases.** "Show everything", a way back to the content, and zooming out
without being thrown back (#333, #382). *Done:* far out, a canvas is drawn from small pictures of its parts. On a phone it moves
only up and down as long as everything fits into the width.

**E6 Images.** Drop or paste an image with any tool active. Three contributors built this
independently. *Done.*

**E7 Finger drawing.** A mode where touch draws, with simulated pressure, for tablets without
an active pen. One finger draws, two move the page. For that, two fingers that move must not zoom by accident: how far
the hand moves is compared with how far the fingers spread (tested with recordings from four devices). *Done:* a line begins
once the finger has moved 6 pixels, so the first of two fingers leaves nothing behind; a hand that comes down later is ignored; when a pen
comes near, one finger moves the page again. Offered once, where no pen has ever been seen and a finger seems to write.

## 4. Extensions (F10)

"A plugin system" is several things, and most of the use comes from the cheap ones:

| Step | What it allows | Cost |
|---|---|---|
| 1. **Files**: templates, pen sets, palettes, themes | Share and install what others made. Can't crash or harm anything, works on every platform. | Comes with F5a and U2 |
| 2. **Programs**: the CLI, `--json`, and the exchange format of F9 | Converters, backups, automation, own scripts. In any language. Desktop only. | Comes with F9 and S3 |
| 3. **Scripts** in the app (JavaScript through Qt's `QJSEngine`) | New actions and buttons: "make a page per lecture", "tidy these strokes". Works on tablets too. | L. Only after N2, whose change events and undo they need, and only if people ask for things that steps 1 and 2 can't do |

**No native plugins (DLLs, `.so`).** They would have to be built for six platforms and for each
version, can't be loaded on iPadOS, and a crash in one takes the notebook with it.

So a plugin system needs no decision now. It only means that F5, F9 and N2 are built with it
in mind.

## 5. What goes

Not everything in 1.x has to be carried into the new UI. Already decided or planned:

| Goes | Instead |
|---|---|
| The launcher as a window of its own | A page in the one window (U7) |
| Dialogs maximized on tablets (`MobileDialogFilter`) | Sheets and pages (U5, U7) |
| The Markdown source editor | F8 |
| PNG icon pairs, inline stylesheets | SVG icons and tokens (U2) |
| `TouchGestureHandler`'s Android and iOS workarounds | One touch path (P1) |

The action bars, annotations with three slots and the notes sidebar get something new as well.
Everything else is in the [list of today's UI](09_UI_LIST.md) (D14).
