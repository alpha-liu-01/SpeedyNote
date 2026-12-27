#pragma once

// ============================================================================
// ContainerMerge - one page or tile out of two versions of it
// ============================================================================
// Both were changed without knowing of each other. Works on the JSON of the files,
// so what this version of SpeedyNote doesn't know is merged as well: an unknown
// object is an object, and an unknown field is that of the newer file.
// ============================================================================

#include "MergeRules.h"

#include <functional>

namespace Merge {

/// A file as merging leaves it. Who has changed it is added at the end, as other
/// files may still have a say in what is in it.
struct File {
    QJsonObject json;
    QHash<QString, ChangeStamp> deleted;
    QHash<QString, ChangeStamp> changed;
    QStringList gone;  ///< Not in `deleted` yet: noted with the time of the merge
    Revision from[2];

    /// The file as it was, to be changed.
    static File of(const QJsonObject& json, const Revision& other);
    /// Its next version, as JSON.
    QJsonObject finished() const;
};

/// What the notebook says about the layers of a canvas.
struct CanvasLayers {
    std::function<bool(const QString& id)> has;
    /// Where strokes of that layer belong: to the one it was merged into, or itself.
    std::function<QString(const QString& id)> into;
    /// Something is left on a layer that was deleted.
    std::function<void(const QString& id)> need;
    std::function<int(const QString& id)> position;
};

struct Counts {
    int conflictCopies = 0;
    int maybeBack = 0;
};

/// @p canvas is null for pages.
File mergeContainer(const Pair& pair, const CanvasLayers* canvas, Counts& counts);

/// If nothing is left on a tile, its file only says so. @return whether that is the case.
bool settleTile(QJsonObject& tile);

// ===== Objects =====

/// The fields of an object that belong together: "" (what it says), "/place", "/size".
QJsonObject objectPart(const QJsonObject& object, const QString& part);
/// @p object with this part of @p from.
void takePart(QJsonObject& object, const QJsonObject& from, const QString& part);
/// If something the user wrote would be lost: @p loser as another object, next to it.
std::optional<QJsonObject> conflictCopy(const QJsonObject& loser, const QJsonObject& winner);

} // namespace Merge
