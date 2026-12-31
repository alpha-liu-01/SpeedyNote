#pragma once

// ============================================================================
// CoverMaker - pictures of notebooks that nobody has opened on this device
// ============================================================================
// Notebooks that came with a sync program, from another folder or in an update have
// no picture yet, or one from before. The launcher asks for those it shows. They are
// made in the background, one after the other, and the ones seen last come first.
// ============================================================================

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QThreadPool>

struct NotebookInfo;

class CoverMaker : public QObject {
    Q_OBJECT

public:
    explicit CoverMaker(QObject* parent = nullptr);
    ~CoverMaker() override;

    /// May be asked for as often as one likes. Each state of a notebook is tried once.
    void want(const NotebookInfo& book);
    /// Nothing more until want() is called again.
    void forget() { m_wanted.clear(); }

signals:
    void made(const QString& bundlePath);

private:
    struct Wanted {
        QString path;
        QString id;
        QString state;  ///< With when it was changed
    };
    void next();

    static constexpr qsizetype kMost = 60;  ///< More than a screen shows
    QList<Wanted> m_wanted;                 ///< The next one is the last
    QSet<QString> m_tried;
    bool m_works = false;
    QThreadPool m_thread;
};
