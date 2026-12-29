#pragma once

// ============================================================================
// DeviceStore - what this device keeps about notebooks, outside of them
// ============================================================================
// Notebooks may be in a folder that a sync program shares between devices. Where
// the user was reading, or where a PDF is on this computer, doesn't belong there.
//
//     <app data>/devicestore/device.json              the id of this device
//     <app data>/devicestore/<notebook id>/<place>/   one folder per notebook
//         place.json      where the notebook is, or since when it is missing
//         view.json       position, active layer, paths of the PDFs
//         index.json      what is on which page (NotebookIndex). Can be rebuilt.
//         history/        earlier versions (NotebookHistory)
//         1.x copy/       the notebook as it was before the upgrade, only where
//                         the user has no access to the folder it is in
//
// A folder copied by hand has the same id as the original, so the place counts as
// well. A notebook that was moved is recognised: nothing is at its old place.
//
// Everything the app keeps outside notebooks belongs in here. On tablets nobody
// else can clean it up, so it goes away together with the notebook (StorageCare).
// ============================================================================

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace DeviceStore {

/// Made up once per installation.
QString deviceId();

/// The notebook's folder. Empty if there is none and @p create is false, or if
/// it can't be made. If the notebook has been moved, it takes over the one of the place
/// where it was, unless @p mayHaveMoved is false.
QString folder(const QString& notebookId, const QString& bundlePath, bool create, bool mayHaveMoved = true);

QJsonObject view(const QString& notebookId, const QString& bundlePath);
QDateTime viewTime(const QString& notebookId, const QString& bundlePath);
bool saveView(const QString& notebookId, const QString& bundlePath, const QJsonObject& view);

/// See NotebookIndex. Empty if there is none.
QByteArray index(const QString& notebookId, const QString& bundlePath);
bool saveIndex(const QString& notebookId, const QString& bundlePath, const QByteArray& data);

/// The notebook is at another place now.
void moved(const QString& notebookId, const QString& from, const QString& to);

/// It isn't at its place, and that isn't because a drive isn't connected.
bool isGone(const QString& notebookId, const QString& bundlePath);

/// Deletes what is kept about the notebook.
void remove(const QString& notebookId, const QString& bundlePath);

/// Of all notebooks.
QStringList allFolders();
/// How long the folder of a notebook stays that isn't there any more.
inline constexpr int kGoneDays = 30;
/// Notes which notebooks are gone, and deletes the folders of those that have been
/// for that long. A drive that isn't connected doesn't count as gone.
void removeGone(qint64 now);

/// Copies of notebooks as 1.x can open them (see NotebookUpgrade).
inline constexpr const char* kOldCopyFolder = "1.x copy";
inline constexpr int kOldCopyDays = 30;
/// Empty if there is none.
QString oldCopy(const QString& notebookId, const QString& bundlePath);
/// Deletes the copies that are older than kOldCopyDays.
void removeExpiredCopies();

QString root();
/// For tests. Empty means the app's data folder again.
void setRoot(const QString& path);

} // namespace DeviceStore
