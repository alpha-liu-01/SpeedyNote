#pragma once

// ============================================================================
// DeletedNotebooks - "Deleted" in the launcher, where there is no recycle bin
// ============================================================================
// On Android and iOS nobody but the app has access to its storage, so it keeps deleted
// notebooks itself, for 30 days:
//
//     <app data>/deleted/<number>/info.json     where it was, and since when it is here
//     <app data>/deleted/<number>/Physics.snb   with the PDFs that were next to it
//
// On computers the system's bin has them (PlatformServices::recycle).
// Any thread, one at a time.
// ============================================================================

#include "../core/NotebookLibrary.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace DeletedNotebooks {

inline constexpr int kDays = 30;

struct Entry {
    NotebookInfo book;   ///< bundlePath: where it is now
    QString from;        ///< Where it was
    QDateTime since;
    int daysLeft(const QDateTime& now) const;
};

QString folder();
/// For tests: another one
inline QString testFolder;
/// The latest first. Reads the disk.
QList<Entry> list();
/// @p shared: PDFs that other notebooks use. An error for the user, or nothing.
QString put(const NotebookInfo& book, const QSet<QString>& shared);
/// @p to: where it is then. Its old folder, or a name with a number if somebody has that by now.
QString putBack(const Entry& entry, QString& to);

/// For good: the notebook, what this device keeps about it, and PDFs that the app has copied and
/// that none of @p others uses. Those of list() that stay belong to @p others as well.
bool remove(const QString& bundlePath, const QString& notebookId, const QList<NotebookInfo>& others);
/// Those that have been here too long. @return how many
int removeExpired(const QDateTime& now, const QList<NotebookInfo>& others);

/// PDFs that one of these notebooks uses
QSet<QString> pdfsOf(const QList<NotebookInfo>& books);

} // namespace DeletedNotebooks
