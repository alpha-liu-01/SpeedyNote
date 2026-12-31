#pragma once

// ============================================================================
// ConflictFiles - which files in a notebook are another version of one of its files
// ============================================================================
// If two devices changed the same file, sync programs keep one version and give the
// other one a new name next to it:
//
//     Syncthing            <id>.sync-conflict-20270103-140311-ABCDEFG.json
//     Nextcloud            <id> (conflicted copy 2027-01-03 140311).json
//     Dropbox              <id> (Ann's conflicted copy 2027-01-03).json
//     ownCloud             <id>_conflict-20270103-140311.json
//     OneDrive             <id>-LAPTOP.json
//     iCloud, Google       <id> 2.json, <id> (1).json
//
// Dropbox and Nextcloud translate theirs. But the names of a notebook's own files are
// known: whatever comes after an id, the place of a tile or "notebook" makes it
// another version, in any language.
//
// Names are relative to the notebook, with "/" between folders.
// ============================================================================

#include <QString>

namespace ConflictFiles {

/// The file that @p file is another version of. Empty if it isn't one.
QString originalOf(const QString& file);

/// Doesn't belong to the notebook: what a save, the app or a sync program is working on.
bool isLeftover(const QString& file);

} // namespace ConflictFiles
