#pragma once

// ============================================================================
// PlaceNames - what the file of a notebook may be called
// ============================================================================
// A folder with notebooks may be shared between computers, so a name has to work on
// all of them. The user's own is in the notebook, the file gets one made from it:
//
//     Chapter 1/2: "Waves"?   ->   Chapter 1_2_ _Waves__.snb
//
// Names that differ only in capitals are the same one, also where the disk disagrees.
// ============================================================================

#include <QString>
#include <QStringList>

namespace PlaceNames {

/// Without ".snb". Empty if nothing is left of it.
QString toFile(const QString& name);

/// What the user sees: the @p name in the notebook if the file is called like it, maybe
/// with a number, or else the file's. It may have been renamed in a file manager.
QString shown(const QString& name, const QString& bundlePath);

/// Equal for names that are the same one
QString key(const QString& name);

/// To sort by: numbers count as numbers, capitals don't. For QCollator, which can do neither on Android.
QString sortable(const QString& name);

/// The entry of the folder with this name, as it is on the disk. Empty if there is none.
QString existing(const QString& folder, const QString& fileName);

/// A path in the folder that nothing has: "Physics.snb", "Physics 2.snb", ... @p name is for
/// the user. @p taken: paths that are spoken for, though nothing is there yet.
QString freePath(const QString& folder, const QString& name, const QString& suffix = QStringLiteral(".snb"),
                 const QStringList& taken = {});

/// Whether both paths lead to the same thing. QFileInfo says so of any two that lead nowhere,
/// such as those of two notebooks in a folder that was just renamed.
bool isSamePath(const QString& one, const QString& other);

/// What sync programs and others keep for themselves, like ".stversions": not for the user, and
/// Windows alone doesn't take it for hidden.
bool isHidden(const QString& name);
/// Whether anything of a path below @p folder is
bool isHiddenIn(const QString& folder, const QString& path);

/// Programs on Windows couldn't open what is inside.
bool isTooLong(const QString& bundlePath);

} // namespace PlaceNames
