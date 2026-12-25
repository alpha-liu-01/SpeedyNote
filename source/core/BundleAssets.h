#pragma once

// ============================================================================
// BundleAssets - which files of a notebook its pages use
// ============================================================================
// Every object, page and notebook lists its files in "assets", relative to the
// notebook ("assets/images/x.png"). Whoever cleans up or copies looks there, so
// files of things that only a newer version knows are safe.
//
// Two files with the same name have the same content: names are made from the
// content, or are ids.
// ============================================================================

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace BundleAssets {

/// Of a page or tile as it is in its file, or of the notebook. Files of versions
/// without "assets" are found by what images and linked notes say.
QStringList of(const QJsonObject& container);

/// The list itself, without names that lead out of the notebook's assets.
QStringList listed(const QJsonObject& json);

/// The file ImageObject::imagePath means; empty if it isn't in the notebook.
QString image(const QString& imagePath);
QString note(const QString& noteId);

/// Whether @p file is one inside "assets/". Names come from files that may be
/// damaged, or made to do harm.
bool isInside(const QString& file);

} // namespace BundleAssets
