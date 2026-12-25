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

**What S2 has to settle:** a PDF page without a file is a page without notes, but it looks
the same while its file hasn't arrived yet. Whoever draws on it then makes a second version.

## 3. Phase S2: the merge model

Merge happens at the **page or tile file level**, using the stroke and object UUID
sets. This needs no CRDT library.

- **Base:** the sync engine keeps a *shadow copy* of each file as last synced
  (in the app's data folder).
- **Three-way merge per page:** take `base`, `mine` and `theirs`.
  - Strokes and objects are compared as **sets by UUID**. Additions from both sides
    win. A deletion on either side wins over "unchanged" on the other. An erased
    stroke is a delete plus adds, so it composes naturally.
  - An object edited on both sides keeps the latest HLC, and the loser is kept as a
    conflict copy of that object.
  - Page properties (background, size) are last-writer-wins by HLC.
- **Manifest merge:** pages are a union minus tombstones. `page_order` is merged as a
  sequence. Keep relative order from both sides, and on a true reorder conflict use
  the latest HLC and surface a notice. Layers merge by layer ID.
- **Fallback:** anything that can't be merged safely becomes a **"Conflicted copy
  (device, date)" page** inserted next to the original. Never drop data silently.

## 4. Phase S3: transports and UI

| Transport | Why | Notes |
|---|---|---|
| **Folder sync** (any external client: Syncthing, Dropbox, OneDrive, Nextcloud desktop, iCloud Drive) | Zero backend work, and many users already do this. | S1 makes it safe, and S2's merge runs when conflicting files appear, e.g. `*.sync-conflict-*` or `* (conflicted copy)*`. |
| **WebDAV (built in)** | Covers Nextcloud, ownCloud, Synology, Koofr, Box and many hosts. **No OAuth app registration and no client secrets in a GPL app.** Implementable with Qt Network (`PROPFIND`, `PUT`, `GET`, `MOVE`, ETags). | **First built-in backend.** |
| S3-compatible | Self-hosters, Cloudflare R2, MinIO. | Later. Needs SigV4 signing. |
| Google Drive, OneDrive, Dropbox APIs | Mainstream users. | Later, if ever. Needs per-provider OAuth apps, consent screens and verification. Folder sync through their desktop clients covers desktop; mobile is the gap. |
| iCloud (iPadOS) | Native expectation on iPad. | Use the app's iCloud Drive ubiquity container plus `NSFileCoordinator`. This is platform-specific and fits the folder-sync model. |

**Engine design**
- Write it as a library (`source/sync/`) used by **both the GUI and the CLI**. Add
  `speedynote sync [--dry-run] [--json]` to keep the CLI-first heritage; headless
  servers and power users' scripts keep working.
- State machine: scan, then diff against the shadow base and remote ETags, then
  pull, merge, push, commit the base. It must be resumable after a crash at any step.
- **Automatic by default:** sync when a notebook is opened and closed, and a while after
  each autosave ([F1](08_FEATURES.md#2-new-features)). Changes from another device reach an
  open notebook through `DocumentSession` (N2), without reopening it.
- Mobile: also when the app comes to the foreground, and on manual pull.
  There is no background sync in 2.0 (Android WorkManager and iOS BGTask can come
  later).

**UI**
- Settings: add an account (WebDAV URL, user, app password stored in the platform
  keychain), choose notebooks or folders.
- Launcher: a per-notebook sync badge (synced, pending, conflict, error) and a
  "Sync now" action.
- A conflict centre listing conflicted pages, with "keep both", "keep mine" and
  "keep theirs", and a link to version history.

## 5. Sub-phases

| ID | Sub-phase | Size | Exit criteria |
|---|---|---|---|
| S0 | Manifest-last commit order, new `notebook_id` on import-as-copy | S | Kill-during-save test: the bundle always opens |
| S1 | Format v4 (§2), including local version history | M–L | v3 to v4 migration tests. Fuzzed partial-write tests. 1.6.3 and alpha1 cannot open or change a v4 bundle. |
| S2 | Merge engine (§3) with a property-based test suite: random concurrent edit sequences, all three merge orders converge | L | Convergence tests pass, and no data is lost |
| S3a | Folder-sync conflict handling | M | Syncthing and Dropbox conflict files merged automatically |
| S3b | WebDAV transport and CLI `sync` (alpha3), then GUI (beta2) | L | Two-device soak test on Nextcloud for a week of real use |
