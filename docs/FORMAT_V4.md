# The notebook format, version 4

This describes how SpeedyNote 2.0 stores a notebook, for people who work on SpeedyNote and for those
who write a tool that reads its files.

- **It is a draft.** Until 2.0.0 it may still change. The field `draft` counts these changes;
  the final version won't have that field.
- **Programs that convert notes from other apps** should wait for the exchange format, which gets a
  document of its own and will change less often than this one.
- SpeedyNote 1.x and 2.0.0-alpha1 use version 3. See [Version 3](#version-3).

## Files

A notebook is a folder whose name ends in `.snb`.

```
Physics.snb/
  .snb_marker                empty; for file managers
  notebook.json              the main file
  pages/<page id>.json       one file per page (paged notebooks)
  tiles/<x>,<y>.json         one file per tile (edgeless notebooks)
  pages/….ocr.json, tiles/….ocr.json   recognized handwriting
  assets/images/…            pictures, named by their SHA-256
  assets/notes/<note id>.md  notes that belong to links
  pdfs/…                     pages of PDFs that came from other notebooks
```

- All `.json` files are UTF-8. Ids are any text without `/`; SpeedyNote uses UUIDs without braces.
- Lengths are in units of 1/96 inch. Colours are `#AARRGGBB`, or `#RRGGBB` without transparency.
- A **package** (`.snbx`) is a ZIP file with the notebook's folder in it, and, if the user wanted it,
  the main PDF as `embedded/<name>.pdf` beside the folder.

Two folders exist only at times, and sync programs should leave them out:

- `.saving/`: a save that isn't in place yet. See [Saving](#saving).
- `.unsaved/`: the saved version of pages whose file is newer than the last save.

## The rules

They let the format grow without a new version, and let a notebook go back and forth between
versions of SpeedyNote without losing anything.

1. **Keep what you don't know.** Fields, types of objects, link slots, and files are written back as
   they were read.
2. **A field never changes its meaning.** Something new gets a new field or a new type. A new *value*
   of a known field counts as a new meaning: older versions would take it for something else.
3. **All objects have the same frame** (type, id, position, size, rotation, order, layer), so an app
   can move, copy and delete one that it can't draw.
4. **Whoever uses a file in `assets/` lists it**, in the field `assets` of the object, the page or the
   notebook. An app deletes only what nobody lists, and only in folders it knows.
   A name never stands for different content.
5. **A notebook names what an app must know.** With an unknown name in `needs_to_open`, an app doesn't
   open the notebook. With one in `needs_to_edit`, it only shows it. Both are lists of names, and no
   names exist so far. They are a last resort, for content that rule 1 can't protect.

What the rules don't cover:

- **Points of a stroke** have `x`, `y`, `p` and `t`, and nothing else is kept. More data per point goes
  into a field of the stroke. It has to cope with a stroke that was cut, moved, scaled or recoloured
  by an app that doesn't know the field.
- `.ocr.json` files can be made again. Nothing unknown is kept there. See [Recognized handwriting](#recognized-handwriting).

## The main file

`notebook.json` says what the notebook is and which pages it has. It is written **only if something
in it changed**. A stroke changes the file of its page and nothing else, so two devices rarely
change the same file. That is also why nothing in here may depend on when the last stroke was made.

| Field | |
|---|---|
| `format` | `4` |
| `draft` | Number of the draft. An app opens drafts up to its own. Without the field, the format is final, and an app that knows only drafts doesn't open it. |
| `needs_to_open`, `needs_to_edit` | See rule 5. May be missing. |
| `id` | Identity of the notebook. A copy made in the app gets a new one; a copy made in a file manager has the same. |
| `name`, `author`, `created` | |
| `mode` | `paged` or `edgeless` |
| `pages` | Paged: the pages in their order, see below |
| `tiles` | Edgeless: `[{"id": "0,0"}, …]` for each tile with content. Maybe with `reach`, see [Tiles](#tiles) |
| `tile_size` | Edgeless: `1024` |
| `reach_margin` | Edgeless: `100`, if `reach` can be relied on |
| `layers` | Edgeless: `id`, `name`, `visible`, `opacity`, `locked`; the lowest first |
| `pdfs` | PDFs used as background, see below |
| `default_background` | For new pages: `type` (`none`, `pdf`, `custom`, `grid`, `lines`), `color`, `grid_color`, `grid_spacing`, `line_spacing`, `page_width`, `page_height` |
| `deleted` | What was deleted, see [Changes](#changes) |
| `marks` | Colours the user gave it, `[1, 3]`: 1 red, 2 orange, 3 yellow (the star of older versions), 4 green, 5 blue, 6 purple, 7 grey. Missing: none. What they stand for is up to each device. |
| `right_to_left` | `true` if the next page is to the left of the one before, as in Japanese books. Missing otherwise. How the pages are arranged (in a column, in a row, one at a time) belongs to the device and isn't in the notebook. |
| `as_on_paper` | `true` if it isn't to be shown dark, see [Dark mode](#dark-mode). Missing otherwise. |
| `ocr_also` | Further scripts in which the handwriting is read here: `["korean", "cyrillic", "greek"]`. Empty: none. Missing: as set in the app. An app that doesn't know one leaves it there. |
| `pdf_invert_…` | Settings of this notebook. Missing means: as set in the app. |
| `ocr_language`, `ocr_auto_recognize`, `ocr_…` | Until beta1. Not used any more |
| `assets` | See rule 4 |
| `old_layer_order` | Only in notebooks that were upgraded, see [Version 3](#version-3) |
| `rev`, `modified_by`, `modified_at` | See [Changes](#changes) |

An entry in `pages`:

| Field | |
|---|---|
| `id` | The page's file is `pages/<id>.json`. |
| `width`, `height` | So that the notebook can be laid out without reading its pages |
| `pdf_page` | Page of the PDF, counted from 0, if there is one in the background |
| `pdf` | `id` of the PDF, unless it is the primary one |
| `has_file` | `true` for a page with `pdf_page` that has a file. Others always have one. |

**A page without a file:** if it has `pdf_page` and no `has_file`, it is that PDF page without any notes.
Otherwise its file is missing. It is shown as missing and stays in the list, as a sync program may bring
the file later. Once a page has a file, it keeps it, even if everything on it was erased: the file says
what was deleted there.

**A page file that isn't in the list** is added at the end if it isn't in `deleted`, and is newer than the
main file or has another `modified_by`. The first is what a crash leaves behind. The second happens if two
devices add pages at the same time: a sync program keeps the main file of only one of them. Tiles are always taken in, as their name says where they
belong.

An entry in `pdfs`:

| Field | |
|---|---|
| `id` | |
| `primary` | `true` for the PDF the notebook was made for. At most one. |
| `name` | File name, to show to the user |
| `relative_path` | From the notebook's folder to the PDF, with `/`. Missing if there is no such path (another drive on Windows). |
| `hash`, `size`, `pages` | To recognize the file. The hash is of a part of the file. |
| `bundled`, `bundled_file`, `page_map` | The pages that are needed are in this notebook, in the file `pdfs/…`. `page_map` leads from the page in the original to the page in that file. |

There are no absolute paths in a notebook: those are different on each device.

## Pages

| Field | |
|---|---|
| `uuid` | The page's id |
| `width`, `height` | |
| `backgroundType` | `0` none, `1` PDF, `2` custom, `3` grid, `4` lines |
| `backgroundColor`, `gridColor`, `gridSpacing`, `lineSpacing` | |
| `pdfPageNumber`, `pdfSourceId` | Like `pdf_page` (`-1` for none) and `pdf` in the list |
| `isBookmarked`, `bookmarkLabel` | |
| `inkForDark` | Pages of PDFs with ink: `true` if the colours of that were chosen for a page that is shown dark, as versions before beta1 did. See [Dark mode](#dark-mode) |
| `layers` | The lowest first: `id`, `name`, `visible`, `opacity`, `locked`, `strokes` |
| `activeLayerIndex` | The layer that was drawn on last |
| `objects` | See below |
| `assets` | See rule 4 |
| `deleted`, `rev`, `modified_by`, `modified_at` | See [Changes](#changes) |
| `pageIndex` | Not used |

## Tiles

A tile covers `tile_size` × `tile_size` units. Tile `x,y` starts at (`x` · `tile_size`,
`y` · `tile_size`); positions in it are relative to that point.

**Strokes** are cut at the edges, see [below](#strokes-across-tiles). Only their thickness reaches over.

**Objects** aren't: one belongs to the tile its corner is in, and may cover many others. So that a
program can draw a part of the canvas without reading every tile, the main file says how far the
objects of a tile reach: `{"id": "0,0", "reach": [0, 0, 3, 1]}` means up to 3 tiles further to the
right and 1 further down (the order is left, up, right, down). It is about the rectangle of an object
after turning it by `rotation`. A tile whose objects stick out by no more than `reach_margin` units on
any side has no `reach`.

If `reach_margin` is missing or isn't 100, `reach` means nothing and has to be worked out from the
tiles. Also, tile files that are newer than the main file may reach further than it says: they are
written first. Who changes objects without updating `reach` has to remove `reach_margin`.

**A tile on which nothing is left** isn't in the list, but its file stays: `"empty": true`, no strokes or
objects, and `deleted`, which is needed for merging. Who draws there again goes on from that file.

A tile has `layers` with only `id` and `strokes`, and leaves out those without strokes; the rest is in
the main file. It also has `objects`, `assets`, `deleted`, `rev`, `modified_by` and `modified_at` like
a page, and `coord_x` and `coord_y`, which nobody reads.

**A layer that the main file doesn't list:** if it is in `deleted.layers`, its strokes are gone, or
belong to the layer it was merged `into`. That one may be deleted as well: follow `into` until a layer is
there. Otherwise an app keeps them and doesn't show them: the main
file may be older than the tile.

## Strokes

`{"id": …, "color": …, "thickness": 3, "points": [{"x": 40, "y": 40, "p": 0.4, "t": 12}, …]}`

`p` is the pressure from 0 to 1, and `t` a time in milliseconds, which may be missing. `thickness` is
the width at full pressure. Moving a stroke, or erasing a part of it, replaces it with new strokes: the
points that belong to an `id` never change. Only the colour and [`says`](#what-was-typed-for-a-stroke) do.

**What is left after erasing a part** has `part_of`, the id of the original stroke, and `part`:
`[2.25, 7]` is from a quarter of the way between points 2 and 3 to point 7, counted from 0 along the points
of the original. A part of a part names the original as well. If two devices erase different parts, only this
tells what both still have. A copy or a stroke that was moved doesn't have these fields.

**Shapes** (from beta1) are strokes with one more field, so whoever doesn't know it shows them right:
`"shape": {"kind": "rectangle", "at": [0, 10, 20, 30, 40]}`. `at` counts points of the stroke from 0, and `kind` says what they are:

| `kind` | The points in `at` |
|---|---|
| `line` | Both ends |
| `arrow` | Its start, the tip, one barb, the tip, the other barb |
| `rectangle`, `triangle`, `polygon` | The corners in turn, the last one is the first again |
| `ellipse` | The first four quarters. Two more points than a full turn. |

It is only a shape as long as the points say so: the last one in `at` is the last of the stroke (not for `ellipse`), and those in between lie on the
straight line from one to the next. A stroke that was cut keeps the field, or loses it, and is ink either way. One that was moved, turned
or stretched is still a shape. In an edgeless notebook, every piece has the field, and it is about the joined stroke.

### What was typed for a stroke

SpeedyNote reads handwriting. Where it read something wrong, the user can type what it says. That is kept with
the ink itself, in every stroke of the word:

`"says": {"text": "Größe", "line": "<id>", "word": "<id>.0002", "strokes": 4}`

- `word` is the same in the 4 strokes that make up the word. What counts is a whole word: if there are fewer or more
  strokes with this `word`, they are read like all others. The field stays nevertheless: undo, or another device, may
  bring the rest back. Without `strokes`, it is as many as there are.
- `line` is the same in all words that were typed together. They stay in one line, whatever is written around them, and in
  the order in which they were typed: that of `word`, which is the `line` with a number of four digits. Without `line`,
  `word` is any id, and the place of the ink says where the word belongs.
- Ink that is written into the middle of such a word later, like a forgotten dot, belongs to it. The text stays.
- It goes wherever the stroke goes: a stroke that was moved, turned, stretched, recoloured or copied still has it. Whoever
  moves or pastes strokes gives them a new `line` and `word`, the same ones for all that had the same. So what is left
  behind doesn't belong to them any more.
- What is left after erasing a part of the stroke doesn't have it.
- An empty `text` means that the ink isn't writing. A space at the end of `text` was typed there; between two words that
  aren't Chinese or Japanese there is one in any case.
- In an edgeless notebook, every piece has the field, and `strokes` counts joined strokes.

### Ink that was made into something else

The ink as somebody wrote it is never thrown away. "Back to my ink" makes the same strokes of it again, also after closing
and on another device. An app that doesn't know these fields shows the result, and keeps them.

**Tidied** ("Tidy up"): only the places of the points changed. The stroke has a new `id`, and `was`:

`"was": {"id": "<id>", "at": [40, 40, 41.5, 43, …], "made": 1798761638000}`

- `at` has `x` and `y` of each point as it was written, as many pairs as there are `points`, in the same coordinates. If the
  number doesn't match, `was` doesn't count.
- `id` is the one the stroke gets back. `part_of` and `part` are there if that stroke had them; the tidied one doesn't.
- `made`: when it was tidied, in milliseconds since 1970. If two devices tidied the same ink, all keep the later one.
- Whoever moves or turns the stroke does the same to `at`, and gives `was` a new `id`, as for a stroke that was moved. If a part is
  erased, what is left has the same part of `at`, and a new `id` in `was`.
- In an edgeless notebook, each piece has its own `was`, with the `id` of the written piece in the same tile. Then `pieces` lists
  all pieces as they were written (`id`, and `part_of` and `part` if they had them), and `points` says how many points they have together. If
  fewer are left, it can't be the same stroke any more and gets another `id`.
- Tidying again begins with `at`, never with what was tidied.

**Made into text** ("Make text"): a `textbox` with one more field:

`"ink": {"at": [80, 97.5], "turned": 0, "page": "<page id>", "layers": ["<layer id>"], "places": [3, 4, …], "strokes": [{…}, …]}`

- `strokes` are whole strokes, with all their fields (also `was`), on the page, or on the canvas (not in the tile).
- `at` and `turned` are the place and the rotation of the box when it was made. If the box was moved since, its ink moves along, and gets other ids then.
- `layers`: one for each stroke, or a single one for all. `places`: how many strokes were below each one in its layer.
- `page` is missing in an edgeless notebook. There, `pieces` has a list like that in `was` for each stroke that was cut, by its number.
- The `id` of the box follows from that of its first stroke (UUID version 5), so two devices that do the same make one box.
- The text may be changed. The ink stays as it was. Exports show only the text.

### Dark mode

Colours in the file are those on paper. An app may show light paper dark. Then it turns opaque ink and text around:
each of red, green and blue becomes itself + 255 − the largest − the smallest of the three. That keeps the hue, and twice it gives the
same colour again. What one writes on such a page is stored turned around. See-through ink (markers) keeps its colour.
Where `inkForDark` is `true`, ink stays as it is, light or dark. Exports are as stored.

### Strokes across tiles

In an edgeless notebook, a stroke is stored in pieces, one in each tile it passes through. Each piece
is a stroke with its own `id`. The line that crosses the edge is in both: the last two points of one
piece are the first two of the next. If that line passes through further tiles without having a point
there, each of them has a piece with just this line.

`joint_end` of a piece and `joint_start` of the next are the same id, made for this one cut. Pieces
belong together if they share that id **and** the two points, and have the same colour and thickness.
(The id alone isn't enough: a layer may have been copied.) Joined, a stroke has the points of the first
piece, and of every other piece those from the third on.

- Who changes one piece changes all of them, or removes the joints.
- If a part is erased, what is left of the first line of a piece keeps `joint_start`, and what is left
  of the last line keeps `joint_end`. Pieces that share the line are cut in the same places.
- Pieces from before version 4 have no joints. They are recognised by the two points alone.

## Objects

| Field | |
|---|---|
| `type` | `image`, `textbox`, `link`. Others are kept, and shown as a frame. |
| `id` | |
| `x`, `y`, `width`, `height` | Before the rotation |
| `rotation` | Degrees, clockwise, around the middle |
| `zOrder` | Among the objects of the same layer |
| `layer` | `id` of the layer it belongs to: it is drawn just below that layer's strokes. `""` means above all layers. |
| `visible`, `locked` | |
| `assets` | See rule 4: `images/….png`, `notes/….md` |

If the layer of an object is gone, the object goes to the layer below. `deleted.layers` says which that
is.

What the types add:

- **`image`:** `imagePath` (file in `assets/images/`), `imageHash`, `maintainAspectRatio`,
  `originalAspectRatio`. `embeddedImageData` and `embeddedImageFormat` hold the picture if its file
  could not be written.
- **`textbox`:** `text` (Markdown), `fontFamily`, `fontSize`, `fontColor`, `backgroundColor`,
  `alignment` (`center` or `right`), `showBorder`, `textLayoutVersion` (missing: an older layout),
  `lineStep`, see [Text on lines](#text-on-the-lines-of-the-paper), `styled`, see
  [Text with a look](#text-with-a-look), and `ink`, see
  [Ink that was made into something else](#ink-that-was-made-into-something-else).
- **`ocr_text`** (until beta1) was recognized text that the user had locked. Its `text` becomes `says` of the strokes in
  `sourceStrokeIds`, as far as they are there. If there are none any more, it becomes a `textbox`.
- **`link`:** `description`, `descriptionUserEdited`, `iconColor`, and
  - `slots`: what is attached, a list of any length. SpeedyNote 1.x had exactly three, so there are never
    fewer than three; what is taken away leaves an `empty` one, unless it was the last of more than
    three. Each is `{"type": "empty"}`, `{"type": "url", "url": …}`, `{"type": "markdown", "noteId": …}`
    (file `assets/notes/<noteId>.md`; it may be missing for a while), or `{"type": "position"}` with
    `x`, `y`, either `pageUuid` or `edgeless`, `tileX`, `tileY`, and for a link between two objects
    `targetObjectId` and `targetSlotIndex`.
  - `pinned`: `true` if its card stays beside the page, else missing. `pinnedAt` (`x`, `y`): where the card
    lies on an edgeless canvas, from the position of the object; missing: next to it.
  - `region`, for highlighted text: `style` (`0` none, `1` marker, `2` underline, `3` dots), `color`,
    `rects` (`x`, `y`, `w`, `h`), and `sourceRange`, which says what text it was made from.

### Text with a look

`text` is Markdown, which has no colours, sizes or centred lines. A box that was written with
SpeedyNote 2.0 also has `styled`: the same text again, with everything about its look.

```json
"text": "# Pythagoras\n\nIn a **right** triangle: $a^2+b^2=c^2$",
"styled": {
  "text_hash": "5d1c0b0e7a3f9a42",
  "paragraphs": [
    {"heading": 1, "pieces": [{"text": "Pythagoras"}]},
    {},
    {"pieces": [{"text": "In a "}, {"text": "right", "bold": true, "color": "#ffda4453"},
                {"text": " triangle: "}, {"text": "a^2+b^2=c^2", "formula": "line"}]},
    {"list": "boxes", "done": true, "pieces": [{"text": "learn it"}]}
  ]
}
```

- **An app that doesn't know `styled` changes `text` and leaves `styled` as it is.** `text_hash` tells:
  it is the start (16 hex digits) of the SHA-256 of `text` in UTF-8. If it doesn't match, `styled` is out
  of date, and `text` counts. An app that writes `styled` writes the same content as Markdown to `text`.
- `fontFamily`, `fontSize`, `fontColor` and `alignment` of the box hold for all text that says nothing else.
- A **paragraph** has `pieces` (missing: an empty line) and
  - `heading`: `1` to `6`. Such text is bold, and 1.6, 1.5, 1.4, 1.3, 1.2 or 1.1 times as large.
  - `list`: `points`, `numbers` or `boxes`; for boxes `done`, if it is ticked. Numbers count on from
    the paragraph before of the same depth; `start` is the first number if it isn't 1.
  - `indent`: how deep, from `0`
  - `align`: `left`, `center` or `right`
- A **piece** always has `text`. A line break within a paragraph is U+2028. Its look: `bold`, `italic`,
  `underline`, `strike`, `font`, `size`, `color`, `background`, and
  - `link`: a URL. `speedynote:page/<page id>?x=…&y=…` is a place on a page of this notebook,
    `speedynote:canvas?x=…&y=…` one on an edgeless canvas.
  - `formula`: `text` is LaTeX, without dollar signs. `line`: in the line, `own`: on a line of its own.
- Unknown fields of paragraphs and pieces are kept as long as the paragraph or piece exists. The same goes
  for unknown values: `"list": "roman"` is shown as a paragraph without a list and written back.
- A box without text, border and background can't be seen or found by anybody. SpeedyNote leaves it out when it
  loads a page.
- **What Markdown can and `styled` can't** (tables, code, quotes, pictures) stays in a box without
  `styled`. Other old boxes get it when their text is changed for the first time, never by looking at them.

### Text on the lines of the paper

`lineStep` of a `textbox` says that its text stands on lines that are so far apart, like those of the
paper. If the upper edge of the box is on a line of the paper, all of its base lines are on lines, too.
Missing or `0`: lines are as high as the font wants.

- The first base line is one `lineStep` below the upper edge, the next one another `lineStep` below that.
- Text that is larger than `lineStep` gets as many of them for each line as it needs. So does a paragraph
  with a formula in it that is higher.
- Headings of level 1 to 3 have an empty line above them, unless they are the first paragraph or come after
  an empty one.
- A formula alone in its paragraph (`own`) takes whole lines, and is in the middle of them.
- The box ends 0.3 `lineStep` below the last base line.

It stays as it is on other paper. An app that doesn't know it shows the text with lines of its own.

## Recognized handwriting

`pages/<page id>.ocr.json` and `tiles/<x>,<y>.ocr.json` say what was read. They can be made again at any time, so they
aren't merged, and nothing unknown in them is kept. What a person typed isn't in there alone, but
[in the strokes](#what-was-typed-for-a-stroke).

```json
{"version": 2, "engine": "2 …", "ink": "12-5f0e…", "with": ["1,0"],
 "lines": [{"at": [40.5, 112], "slope": 0.02, "high": [-14, 11], "strokes": ["…", "…"], "beside": ["…"],
            "words": [{"text": "Für", "x": [0, 31.5], "cuts": [0, 12, 22, 31.5], "sure": 0.93, "others": ["Fur"]},
                      {"text": "Übung", "x": [40, 96], "typed": true}]}]}
```

- A line begins at `at`, in the middle of its height, and goes down by `slope` for each step to the right. `high` is how far
  it reaches above and below that, `x` from where to where a word goes **along the line**, and `cuts` where its characters
  begin and end. `cuts`, `sure` (0 to 1) and `others` (what else it could be) may be missing. `"math": true`: it looks like a formula.
- `strokes` are those in this file. In an edgeless notebook, a line belongs to the tile it begins in and may go on in others;
  `beside` has the strokes there. `with` lists the tiles that have to be looked at again if something in this one changes.
- **Formulas** are words in LaTeX, `"$x^2$"`, or `"$$\\frac{1}{2}$$"` if the line is nothing else. Everything between the signs is
  one word. A dollar that somebody wrote is a word as well, but has no second one.
- `thorough` is what "Read thoroughly" said about the line: `[{"ink": "5e1f…", "text": "…", "sure": "9987…"}]`. `words` already has it, in
  its places. `ink` is made from the strokes, `sure` has a digit for each character of `text`. If the page is read again and the
  strokes of the line are the same, it is used again, so that nothing has to be asked twice.
- `"wide": true`: the writing goes on over so many tiles that it was read in parts.
- A line of which a stroke is gone is out of date.
- `engine` begins with a number that grows with what SpeedyNote can read, then has a name and the further scripts that were
  looked for (`"2 speedynote korean"`). What has a smaller number, or lacks a script that is wanted now, is read again.
- `ink` tells whether the strokes are still the ones that were read, in the same order and with the same `says`. How it is
  made may change: if it is another one than expected, or missing, the page is read again.
- Version 1 (until beta1) has `blocks` with `text`, `rect` and `words`. They are used until the page is read again. Its `suppressedStrokeIds` aren't
  writing: these strokes get `says` with an empty `text`.

## Changes

Made for merging the changes of several devices. How that is done is in
[06_SYNC.md](2.0_rework/06_SYNC.md#3-phase-s2-the-merge-model).

- **`rev`** goes up by one with each save of the file. Of two versions where one was made from the
  other, the higher one is newer.
- **`modified_by`** is the id of the device. It is made up once per installation and says nothing about
  the device or its user. A version that came from merging has an id made from what was merged.
- **`modified_at`** is `2026-12-25T14:03:11.123Z`, in UTC. Several changes in one millisecond have
  `/0001` and so on at the end. Comparing the texts compares the times. A device whose clock is slow
  uses the time of the change it follows, plus one. A time more than a day ahead isn't followed.
- **`known`** says from which versions this one was made: `[["<device>", "<from>", "<to>"], …]`. Each row
  stands for changes that one device made one after the other, this version included. If neither of two
  versions knows the other, both were changed apart. At most 40 rows; the oldest go first.

Older files don't have these fields until they are written again.

**What was deleted** is listed, so that nobody takes it for something new when it turns up again:

- In the main file: `"deleted": {"pages": […], "tiles": […], "layers": […]}` with `id`, `deleted_at` and
  `deleted_by`, and
  - pages: `after`, the id of the page before it (missing or `""` for the first), and `known`, that of the page's
    file at that time. Who has a version that isn't in there has changed the page since.
  - layers: `below`, the id of the layer that its objects went to, and `into`, that of the one it was
    merged into. Either may be deleted as well.
- In pages and tiles: `"deleted": [{"at": …, "by": …, "ids": […]}]` with the ids of strokes and objects, and
  on pages, layers. If a part of a stroke is erased, the original is listed too.

**What was changed** is listed in the same way, `"changed": [{"at": …, "by": …, "ids": […]}]`, if it isn't new.
The last change of each counts. The names are

- `<stroke>`: its colour. `<stroke>/says`: what was typed for it. `<object>`: its content, `<object>/place` (`x`, `y`, `rotation`, `zOrder`, `layer`,
  `visible`, `locked`) and `<object>/size`. An object that comes from another page has `/place` there.
- `<layer>/<field>`, and `layers` for their order
- on a page: `background`, `size`, `bookmark`
- in the main file: `pages` for the order, and the names of its fields

Entries of both lists are dropped after 90 days, except layers: a tile may be read for the first time years
later. A page or tile that was changed after it was deleted comes back.

Notes (`assets/notes/<noteId>.md`) have the same fields in the lines at their top, as
`revision: {"rev": …, …}`. Other lines there, such as `tags` of another program, are kept.

## Saving

A save changes several files, and it counts as a whole or not at all:

1. The new files are written to `.saving/`.
2. `.saving/complete.json` is written. It lists the files to put in place (`files`) and those to
   delete (`removed`).
   **From here on the save counts.**
3. The files are moved into place, the main file last, and `.saving/` is deleted.

Whoever opens a notebook with a `.saving/complete.json` does step 3 again. `.saving/` without that file
is of no use and can be deleted.

## What is not in a notebook

Where the user was reading, the active layer of an edgeless notebook and the absolute paths of its PDFs
belong to the device. They are in the app's data folder, in `devicestore/` (see
[DeviceStore.h](../source/core/DeviceStore.h)). So are its earlier versions
([NotebookHistory.h](../source/core/NotebookHistory.h)): each device has those that it replaced itself.

## Version 3

SpeedyNote 1.x and 2.0.0-alpha1 have `document.json` instead of `notebook.json`. **They don't check for
newer versions:** they open what they understand, and lose the rest when saving. That is why the main file
has a new name. Without a `document.json` they can't open the notebook.

- Version 3 is read as before. **The first change upgrades a notebook**; opening it, renaming it or
  packing it doesn't. Before that, a copy goes to the folder `SpeedyNote 1.x copies` next to it, which
  1.6.3 can open.
- Only the main file and the pages that changed are written. Other pages stay as they are. In those,
  objects have a number instead of a layer: `layerAffinity` is the index of the layer the object belongs
  to, minus 1. In tiles that number refers to `old_layer_order`, the ids of the layers at the time of the
  upgrade.
- If both main files are there, `notebook.json` counts. The other one is renamed to
  `document (SpeedyNote 1.x, <time>).json`, and the user is told.

[NotebookFile.cpp](../source/core/NotebookFile.cpp) has the conversion (`fromV3`).
