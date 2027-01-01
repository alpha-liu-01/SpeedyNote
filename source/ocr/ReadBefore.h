#pragma once

// ============================================================================
// ReadBefore - which pages of a notebook still have to be looked at
// ============================================================================
// Old notebooks are read while nothing else happens, page by page, over days if need be.
// Opening every page each time only to see that it was read would keep a tablet busy, so
// this remembers what the file of each page or tile looked like when it was read: 16 bytes
// for each, in a file on this device that may be lost at any time.
//
// Only what changed is looked at again. Looking doesn't always mean reading, see
// InkReader::Job::onlyOutdated. For one thread.
// ============================================================================

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

class ReadBefore
{
public:
    /// @param bundle The notebook's folder
    /// @param file Where to remember it
    /// @param by What reads. Another one has to look at everything again
    ReadBefore(const QString& bundle, const QString& file, const QString& by);

    /// Names of the files without ".json": ids of pages, or "x,y" of tiles. In no order.
    QStringList left();
    /// It was looked at, as it was when left() was called.
    void done(const QString& name);
    /// @p soon: not each time
    void save(bool soon = false);

    /// The file for a notebook, by its id
    static QString fileFor(const QString& notebookId);

private:
    QString m_bundle, m_file;
    QByteArray m_by;
    QHash<quint64, quint64> m_known;    ///< Name → what the file looked like
    QHash<QString, quint64> m_left;
    int m_new = 0;
};
