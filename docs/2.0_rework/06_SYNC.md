# Workstream S: Sync 2.0 (sync-safe format, then GUI cloud sync)

> Part of the [2.0 rework docs](README.md). The storage overview is in
> [01_OVERVIEW.md §7](01_OVERVIEW.md#7-storage-cli-and-sync-the-root-of-complaint-4).
> Sync is the **highest data-loss-risk feature** in 2.0. It ships as *experimental*
> and depends on local version history being in place first.

---

## 1. What makes sync hard today

*As of 1.6.3 and alpha1. alpha2 settles 1 to 5 and 7 (§2).*

| # | Problem | Where |
|---|---|---|
| 1 | **The manifest is committed before the pages.** A sync client uploading mid-save can capture a manifest that references pages not yet written. | `Document.cpp:4883-4898` |
| 2 | **The manifest is a conflict hotspot.** `page_order`, page metadata, PDF sources, `tile_index` and layers all live in `document.json`, and even edgeless navigation (`last_position`, `position_history`) dirties it. | `Document.cpp:4785-4828` |
| 3 | **No tombstones, revisions or device IDs.** A deleted page and a page that hasn't arrived yet look the same. The only freshness signal is local wall-clock `last_modified`. | `Document.cpp:4960-4979` |
| 4 | **Device-local data inside synced files**: absolute `pdf_path`, viewport position. External PDFs live outside the bundle entirely. | manifest |
| 5 | **Import-as-copy keeps `notebook_id`**, so two notebooks share one ID. | `NotebookImporter.cpp` |
| 6 | **Stroke identity changes under edits.** Erasing splits strokes into new UUIDs, and edgeless strokes are split at tile edges. This is fine for set-based merging; see §3. | `VectorStroke.h:418`, `DocumentViewport.cpp:6664` |
| 7 | **Non-atomic writes on HarmonyOS.** | `platform/BundleFile.h` |
| 8 | **Derived data is mixed with authored data**: thumbnails, and OCR sidecars that may contain user-edited text. | |

The good news: per-page files, incremental saves and per-stroke UUIDs already exist.
That is most of what a mergeable format needs.

## 2. Phase S1: a sync-safe bundle format (v4)

These changes help everyone who puts notebooks in Syncthing, Dropbox, OneDrive
or iCloud Drive. They come with 2.0 only; 1.x stays as it is.

**Built for alpha2, except items 7 and 8.** The format itself is described in
[FORMAT_V4.md](../FORMAT_V4.md); this section says why it is that way.

1. **A save is all or nothing.** The new files go to a folder `.saving/` inside the
   notebook, then a note that lists them. From then on the save counts: the files are
   moved into place, and if that is interrupted, whoever opens the notebook next
   finishes it. On load, page and tile files that no list mentions are taken in, and
   missing ones are shown as missing and stay in the list. (Built for alpha2.)
   Sync programs should ignore `.saving/` and `.unsaved/` (the last saved version of
   pages that were written early, for closing without saving).
2. **Split the manifest:**
   - `notebook.json`: identity, format version, page order, layer definitions, PDF
     sources (with *relative* or content-hash references only). It is written only if
     one of these changed, not with every stroke.
   - **The app's own data folder**, outside the notebook and never synced: last position,
     position history, absolute PDF paths, UI state, version history. It has one storage
     limit and is cleaned up when a notebook is deleted, because on a tablet nobody could
     reach it otherwise.
3. **Per-file metadata:** the main file and each page or tile file gets `rev` (a monotonic counter),
   `modified_by` (a device UUID generated once per install) and `modified_at` (a
   hybrid logical clock, which doesn't follow a clock that is more than a day ahead).
4. **Tombstones:** deleted pages, tiles and layers in the main file, each with a
   time and device, dropped after 90 days (layers never). Deleted strokes and objects
   are recorded in the file of their page, which is needed for merging (§3).
5. **Import-as-copy regenerates `notebook_id`.**
6. **Atomic writes everywhere.** HarmonyOS refuses to rename files in user folders. There
   the files of item 1 are copied into place, and the originals stay until the copies are
   complete.
7. **Separate derived from authored data:** thumbnails stay in the app cache, which is
   already the case. OCR sidecars are split into *derived recognition results*
   (rebuildable, not merged) and *user edits* (authored, synced).
8. **Local version history:** keep earlier revisions of each page file, thinned out over
   time, in the app's data folder. This gives "Restore previous version" and is the safety net that
   makes sync acceptable. It is useful on its own as a feature, too.

9. **Room for what comes later, without having to know it.** v4 settles the container
   (files, save order, identity). Content can grow at any time under these rules:
   - **An app keeps what it doesn't know** (fields, object types, files) and writes it back
     unchanged. (Done in alpha2. 1.x and alpha1 drop unknown objects and delete their images.)
   - A field never changes its meaning. New things get a new field or a new object type.
   - All object types share a common frame (id, position, size, order, layer), and each object
     lists the files it uses, so that unknown ones can still be moved, copied and cleaned up.
   - A notebook can name features that an app must know to open or to edit it.

   So [templates, shapes, rich text](08_FEATURES.md#2-new-features) and
   [new annotations](09_UI_LIST.md#2-notes-and-annotations) don't have to be designed first.

v3 bundles open read-write and are upgraded by the first *change*; reading, renaming and
packing don't upgrade them. Keep the v3 reader for the life of 2.x.

**There is no way back to 1.x after that**, so the upgrade keeps a v3 copy of the
notebook in the folder `SpeedyNote 1.x copies` next to it, and the app says so once. Without
enough space for the copy, nothing is upgraded without asking. (alpha1 still writes v3.)

**1.x must not be able to open a v4 notebook.** 1.6.3 and alpha1 don't refuse newer versions:
they log a warning, open what they understand, and write it back as v3, which would lose
everything new. That happens as soon as someone syncs a folder between a 2.0 tablet and a
1.6.3 PC. So v4 gets a **manifest with another file name** and leaves no `document.json`
behind; the old versions then fail to open it and change nothing. From v4 on, the app opens
notebooks of a newer version read-only or not at all.

**A PDF page without a file** is a page without notes. If its file only hasn't arrived yet, the main
file says so (`has_file`): the page is shown as missing and can't be drawn on until then. A page that
once had a file keeps it, also when it is empty again, as only the file can say what was deleted.

## 3. Phase S2: the merge model

**Built for alpha3** in `source/sync/`, no CRDT library. Nothing in the app uses it yet: that starts with
`speedynote sync` (S3b). It takes two copies of a notebook and makes one, by looking at files only.

**When in doubt, keep.** At worst something comes back that was deleted, or is there twice. Never the
other way round.

### Which of two versions counts

- **Every file knows from which versions it was made** (`known` in [FORMAT_V4.md](../FORMAT_V4.md#changes)).
  If one was made from the other, it counts as it is. Only if neither knows the other, they are merged.
- **Every file says what was deleted and changed in it, and when** (`deleted`, `changed`). A change that the
  other version knows of isn't news. If it has something else there all the same, that is newer.
- **A common earlier version isn't needed.** If there is one (from the history), it helps where the lists
  say nothing: they forget after 90 days.
- **The result doesn't depend on who merges**, to the byte. So two devices that merge the same two
  versions don't make a new conflict.

### The rules

| What | Rule | Example |
|---|---|---|
| **Strokes, objects, pages, layers: new** | Kept | You write on page 3 on the tablet and on the PC: page 3 has both. |
| **Deleted on one side, unchanged on the other** | Deleted | You erase a word on the tablet. It goes on the PC as well. |
| **Deleted on one side, changed on the other** | Kept | You delete a text box on the PC and add a line to it on the tablet: it stays, with the line. The same for a page on which somebody has written since. |
| **Deleted, then brought back by undo** | Kept, if whoever has it knows of the deletion | You erase a stroke, it is synced, you undo: the stroke comes back on the other device too, though that one has noted the deletion. |
| **Nobody can tell** | Kept, and counted, so that the app can say so | The tablet lay in a drawer for half a year. What the PC deleted long ago is there again. |
| **Parts of a stroke erased on both sides** | What neither has erased stays | The start of a line erased on one, the end on the other: the middle is left. Without `part_of` (older notebooks), both pieces stay, so the line looks whole again. |
| **A stroke got a colour on both sides** | The later colour | |
| **A stroke got a colour on one side and was erased on the other** | It stays, in the new colour | |
| **On both sides somebody typed what the same ink says** | The later text. With a new colour on the other side, both count | |
| **Somebody typed what ink says, and it was erased on the other side** | It stays, with the text | |
| **The same ink was tidied on both sides** | It is there once, as the later one has it | Without `was`, the line would be there twice, one version on top of the other. |
| **Tidied on one side, recoloured or corrected on the other** | The tidied one, with the new colour and text | |
| **Tidied on one side, a part of it erased on the other** | The tidied one, whole. The same as with a stroke that was moved | |
| **Back to the ink on one side, recoloured on the other** | The ink, in the new colour | |
| **Made into text on both sides** | One text box. If they say different things, a copy lies next to it, and the ink is kept once | |
| **An object was moved or resized on both sides** | The later place, the later size | Moved on one and made larger on the other: both count. |
| **An object was moved to different pages** | It is there once, on the page where it was put last | |
| **Moved on one side, its text changed on the other** | Both count | |
| **Its content was changed on both sides** (text; description, targets or marked text of a link) | The later one stays, the other one lies next to it as a copy, a little lower to the right | Two versions of a text box: you see both and delete one. If only the look of the text was changed on both sides (colours, bold), there is no copy: the later one counts. |
| **Only the look of an object** (font, colour) differs | The later one | |
| **Order of pages** | If one side moved pages, its order counts. If both did, the later one's, and the app says so. New pages go after the page they followed. No page is lost or there twice. | You sort the pages on the PC and add one after page 5 on the tablet: the PC's order, with the new page after the old page 5, wherever that is now. |
| **Settings of a page or the notebook** (background, bookmark, name …) | Each by itself, the later one | A bookmark from the tablet and squared paper from the PC: the page has both. |
| **Layers** | A deleted one comes back only if something new was drawn on it. If it was merged into another, the strokes go there. | |
| **All pages or all layers deleted** by one or the other | One stays | |
| **Notes** (`.md`) | Both texts, one after the other, with a line between | |
| **Pages taken from the same PDF** | Both. If neither file has all of them, the notebook gets a second PDF. | |
| **Pictures** | Named by content, so there is nothing to merge | |
| **What this version doesn't know** | Unknown objects like any other. If a field or file differs: the newer field; both files | An object from 2.1 survives a merge in 2.0. |
| **Strokes across tiles** | Pieces that don't fit any more are no longer joined | One half got another colour: two strokes from then on. |
| **A damaged file** | The other one's, and the app says so | |

**A deletion says which version it knew.** If the last change of a page isn't among them, the page is kept, also if that
change arrives later and alone, as a single file: the merge puts the page back into the list. If a sync program brings a tile
with strokes on a layer that was deleted meanwhile, the app shows them on the layer below, as it does with objects.
A page file that is in no list and that whoever deleted the page knew is removed.

Before a notebook is changed by a merge, its files go to the history of this device.

**What it can't tell:** versions are told apart by device. If two copies of a notebook on the *same* device are both
changed, neither says that it doesn't know the other, and the later version of a page counts. An old backup that is put
in the place of a notebook and then synced is the latest version, too. What was there before is then only in the history
of the devices that had it.
Two copies in different places are safe since beta1: `FolderMerge` knows that they are two.

**Corrected here:** an earlier version of this page said that an object has the time of its last change.
It hasn't; the lists of its file have that. It also said a conflict makes a second page. Objects are
precise enough.

### What may depend on the order

With two copies, the order makes no difference. With three or more that all changed without knowing of
each other, it makes no difference to **what is there**. These may differ until all have met, and then
they are the same everywhere:

- the order of pages or layers, if two devices moved them or one deleted some
- which stroke is on top, if several drew in the same place
- where a copy of a text box lies, and whether there is one more of it
- how much is left of a stroke that one gave another colour and two others erased parts of
- on which layer something is, if one merged or deleted layers that others went on using
- whether ink is tidied, and its colour, if one tidied it, another changed it and a third erased it

### How it is tested

- `--test-merge`: the rules one by one, also with a notebook "from the future".
- `--test-merge-random`: devices change a notebook at random through the app's own tools. Three copies are
  merged in every order and compared; then they go on and merge in turns, six rounds, until all have
  met. Each thing in the result is traced back: nothing may be missing that nobody deleted, and nothing
  may be there that all had deleted. A case can be repeated by its number.
- Two real devices with Syncthing in between, both writing on the same pages for a minute.

A page that is open in the app while its file is replaced isn't merged right away: the app keeps both versions
in the history and says so (since alpha2). `speedynote sync` merges them later.

## 4. Phase S3: transports and UI

| Transport | Why | Notes |
|---|---|---|
| **Folder sync** (any external client: Syncthing, Dropbox, OneDrive, Nextcloud desktop, iCloud Drive) | Zero backend work, and many users already do this. | S1 makes it safe, and S2's merge runs when conflicting files appear, e.g. `*.sync-conflict-*` or `* (conflicted copy)*`. |
| **WebDAV (built in)** | Covers Nextcloud, ownCloud, Synology, Koofr, Box and many hosts. **No OAuth app registration and no client secrets in a GPL app.** Implementable with Qt Network (`PROPFIND`, `PUT`, `GET`, `MOVE`, ETags). | **First built-in backend.** |
| S3-compatible | Self-hosters, Cloudflare R2, MinIO. | Later. Needs SigV4 signing. |
| Google Drive, OneDrive, Dropbox APIs | Mainstream users. | Later, if ever. Needs per-provider OAuth apps, consent screens and verification. Folder sync through their desktop clients covers desktop; mobile is the gap. |
| iCloud (iPadOS) | Native expectation on iPad. | Use the app's iCloud Drive ubiquity container plus `NSFileCoordinator`. This is platform-specific and fits the folder-sync model. |

### What is built (alpha3)

`speedynote sync <folder>` merges what a sync program left; with `--server` it also keeps the folder and a
folder on a WebDAV server the same. Both are a library in `source/sync/`, for the app to use later.

| File | What it does |
|---|---|
| `ConflictFiles` | Knows the names that Syncthing, Dropbox, Nextcloud, ownCloud, OneDrive, iCloud and Google give to a second version. Some translate theirs, so what counts is that something follows the id of a page, the place of a tile or `notebook`. |
| `LocalMerge` | Merges all versions of a notebook that are on the device, in memory, and then changes the notebook once: conflict files, versions in the history that the app wrote over, and one from a server. |
| `FolderMerge` (beta1) | What sync programs leave of whole notebooks, see below. Then `LocalMerge` for each. |
| `WebDav` | The requests, several at a time, and when to try again |
| `ServerSync` | One notebook after the other: look, fetch, merge, send, take note |
| `NotebookLock` | The app holds it while a notebook is open, `sync` while it merges |

**Rules for conflict files**

- Sorted by name on every device, so that several versions of a page are merged in the same order everywhere.
- Deleted when what was in them is saved. Those that can't be read, or are of another notebook, stay and are named.
- Both versions go into the history: "before merge" and "other copy".

**Rules for whole notebooks** (beta1, `FolderMerge`)

A sync program knows files, not notebooks. Since folders are used for order (F11), notebooks are renamed and moved all the time, and
two devices don't always hear of it in time.

| What happened | What is left | What `sync` does |
|---|---|---|
| Both devices made an "Untitled" while offline | One folder with the files of two notebooks, one main file under a conflict name | Two notebooks again. Pages belong to whoever lists them, tiles to whoever has their layers. If nobody says so, they stay. |
| One renamed or moved a notebook, the other wrote in it | The written pages at the old place, without the rest | They go into the whole one |
| The same, without a main file, or with one under a conflict name | Pages of nobody | They go to the notebook that lists them. If there is none any more, it is a notebook again. |
| Both moved it to different places | The same notebook twice, both whole | Nothing, but it says so: this could be a copy that somebody made. `--join` brings them together. |
| One deleted it, the other wrote in it | What was written, without the other pages | Stays. The rest is with the device that deleted it, for 30 days or in its recycle bin. |

- **Only after ten minutes without a change** in the folder: while files are still arriving, it looks the same.
- **Afterwards the whole notebook counts as changed**, by its files' times. The other device's deletions may not have arrived yet, and a sync
  program lets a change win against a deletion.
- **One device may have written in both halves.** Versions are told apart by device, so the later one would seem to know of the
  other. For such a merge, what the two don't have in common counts as made by somebody else.
- Tested with two devices that write, move, rename and delete in the same few notebooks at the same time (`SN_SHARED` in `NotesFolderTests`), then with
  `sync` on both at once: every stroke has to be there afterwards, and both folders have to be the same.

**Rules for a server**

- **A file is only replaced if it is still the one that was fetched** (`If-Match`). If not, another device was
  faster: look and merge again.
- **Conflict files first**, merged and saved by themselves. Then the server.
- **If the main file changed there, every page and tile changed here is fetched as well.** Only so the merge can tell what the
  other device had seen when it deleted something.
- **Order of a save:** pictures, PDFs and notes, then pages and tiles, then `notebook.json`, then what is deleted. Whoever
  looks in between sees a complete notebook. When fetching, `notebook.json` comes first: what it lists is there by then.
- **A new notebook** begins with a file `.sending` with its id. It goes when `notebook.json` is there. Until then other
  devices leave the notebook alone, and one with another notebook of the same name stays out.
- **Taking note comes last.** What the device knows about the server is written down after it is true. If it is
  interrupted, the next time looks again, and merging the same thing twice does nothing.
- **A page or picture missing on one side isn't deleted for that reason.** A page goes if the main file notes it as deleted.
  A picture goes if nothing in the notebook names it.
- **Whole notebooks** that are missing on one side are only named, never deleted on the other. `--bring-back` gets them again.
  Renamed ones are recognised by their id. A different notebook with the name of one on the server never replaces it: `sync`
  says so, and nothing happens until one of them gets another name.
- **What is known about the server belongs to one folder on the device.** Another folder begins with knowing nothing, so
  everything is fetched and compared, also if it is a copy of the first one.
- **PDFs next to a notebook** go along if the notebook uses them and they are in the synced folder. If they differ, both stay.

**Servers differ.** The first time, a test file shows whether the server looks at `If-Match`. If it doesn't (rclone, for example),
`sync` looks at each file right before it sends one, and says so: there, two devices shouldn't sync in the same second. If a
server gives no tag for what was sent (Apache), pages are fetched once more the next time. On Nextcloud and ownCloud a folder's tag
changes with anything in it, so finding out that nothing is new takes one request for each folder with notebooks, however many are in it.

**The password** comes from a file that only the user can read, or from `SPEEDYNOTE_SYNC_PASSWORD`. It is only sent encrypted (or to
this computer), never to another server than the one in the address, and it isn't in any message.

### How it is tested

- `--test-sync`: conflict files, history, locks.
- `--test-server-sync`: up to three devices and a server in memory. It breaks off at every single request, before or after doing what it
  was asked; another device syncs at each step; answers are cut, late or missing; and random changes with random failures. After each
  request that changes something, the notebook on the server has to be complete.
- The same with real servers: `SPEEDYNOTE_TEST_SERVER`, `_USER`, `_PASSWORD` (Nextcloud, Apache, rclone).

### For the app (2.0.0)

- **Automatic by default:** sync when a notebook is opened and closed, and a while after
  each autosave ([F1](08_FEATURES.md#2-new-features)). Changes from another device reach an
  open notebook through `DocumentSession` (N2), without reopening it.
- Mobile: also when the app comes to the foreground, and on manual pull.
  There is no background sync in 2.0 (Android WorkManager and iOS BGTask can come
  later).

**UI**
- Settings: add an account (WebDAV URL, user, app password stored in the platform
  keychain).
- **Sync is a setting of a notes folder** ([F11](08_FEATURES.md#2-new-features), decided Dec 2026): "Keep in sync
  with...". Everything in it is synced, with its subfolders. On computers there can be several notes folders, each with
  its own setting. Notebooks outside of them aren't synced.
- **A warning if another program already syncs the folder.** OneDrive and iCloud often do that with *Documents*, where
  the notes folder is by default. Two programs would then sync the same files.
- **A notebook deleted on one device** goes to the recycle bin or "Deleted" on the others too (decided Jan 2, 2027). If one of them has changes
  that weren't synced yet, the notebook stays, and the app says so. So a deletion has to be noted on the server: a notebook that is only missing
  is still never a reason to delete one.
- Launcher: a per-notebook sync badge (synced, pending, conflict, error) and a
  "Sync now" action.
- **A list of what was merged**, with a link to the version history, which has both versions. No "keep mine" or "keep theirs" in 2.0.0
  (decided Jan 2, 2027).

## 5. Sub-phases

| ID | Sub-phase | Size | Exit criteria |
|---|---|---|---|
| S0 | Manifest-last commit order, new `notebook_id` on import-as-copy | S | Kill-during-save test: the bundle always opens |
| S1 | Format v4 (§2), including local version history | M–L | v3 to v4 migration tests. Fuzzed partial-write tests. 1.6.3 and alpha1 cannot open or change a v4 bundle. |
| S2 ✅ | Merge engine (§3), built for alpha3, with a property-based test suite: random concurrent edit sequences, all three merge orders converge | L | Convergence tests pass, and no data is lost |
| S3a ✅ | Folder-sync conflict handling (`speedynote sync`, alpha3). In the app by itself: 2.0.0. | M | Syncthing and Dropbox conflict files merged automatically |
| S3b | WebDAV transport and CLI `sync` (built for alpha3), then GUI (2.0.0) | L | No data lost in the tests with several devices and real servers. A week of real use isn't required for 2.0.0 (decided Jan 2, 2027) |
