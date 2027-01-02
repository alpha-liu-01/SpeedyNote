#pragma once

// ============================================================================
// AlsoRead - the scripts that somebody ticks, and their files
// ============================================================================
// `AlsoRead` in QML. Latin letters, Chinese and Japanese are always read. Korean, Cyrillic
// and Greek have a file each (ReaderFiles) that is fetched once, when it is ticked. After
// that no network is needed.
//
// There are ticks for all notebooks, and a notebook can have its own. Who unticks a script
// that nobody else uses gets the space back.
// ============================================================================

#include "Download.h"

#include <QHash>
#include <QObject>
#include <QStringList>
#include <QVariant>

#include <functional>

class AppState;
class Document;

class AlsoRead final : public QObject
{
    Q_OBJECT
    /// The notebook in use has ticks of its own.
    Q_PROPERTY(bool ownTicks READ hasOwnTicks WRITE setOwnTicks NOTIFY changed)

public:
    /// @p open: all notebooks that are open
    AlsoRead(AppState* app, std::function<QList<Document*>()> open, QObject* parent);
    ~AlsoRead() override;

    /// Goes on with what wasn't finished the last time.
    void start();

    /// For each script: `id`, `name`, `own` (in itself), `size` (text), `on`, `state`, `part` (0 to 1)
    /// and `trouble` (text). `state`: "away", "coming" or "here"
    /// @p ofNotebook: the ticks of the notebook in use
    Q_INVOKABLE QVariantList rows(bool ofNotebook) const;
    /// Ticked, its file is fetched if it isn't here. Otherwise that is stopped, or the file removed
    Q_INVOKABLE void set(const QString& id, bool on, bool ofNotebook);
    /// Once more, after trouble
    Q_INVOKABLE void fetch(const QString& id);
    /// The names of those that are ticked, for a line in the settings
    Q_INVOKABLE QString summary(bool ofNotebook) const;
    static QString nameOf(const QString& id);

    bool hasOwnTicks() const;
    void setOwnTicks(bool own);

    static QString textOf(Download::Trouble trouble);

    /// A script that somebody with these languages may want, and hasn't been asked about yet. Or empty
    static QString toOffer(const QStringList& languages);

    /// It was there, but can't be used
    void isBroken(const QString& id);

signals:
    void changed();
    /// Other scripts can be read from now on.
    void usableChanged();

private:
    struct Coming {
        Download* download = nullptr;
        qint64 bytes = 0;
        QString trouble;
    };
    QStringList ticks(bool ofNotebook) const;
    bool isUsed(const QString& id) const;
    void dropIfUnused(const QString& id);

    AppState* m_app;
    std::function<QList<Document*>()> m_open;
    QHash<QString, Coming> m_coming;
};
