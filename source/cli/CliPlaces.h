#pragma once

// ============================================================================
// CliPlaces - the notes folder for the commands
// ============================================================================
// Without a folder, a command means the notes folder of the launcher, and a notebook
// can be named as it is there: "speedynote history Physics/Optics". What is in the
// current folder comes first, as with any other program.
// ============================================================================

#include <QString>
#include <QStringList>

namespace Cli {

/// The notes folders that are there.
QStringList notesFolders();

/// As a clean, absolute path: in the current folder, or else in a notes folder, there also
/// without ".snb". If it is nowhere, as if it were in the current folder.
QString placeOf(const QString& argument);

/// All notebooks in the notes folders, without what sync programs keep for themselves.
QStringList allNotebooks();

} // namespace Cli
