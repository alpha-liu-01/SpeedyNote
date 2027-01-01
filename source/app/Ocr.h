#pragma once

// ============================================================================
// Ocr - Reading the handwriting in a window's notebooks
// ============================================================================
// Says what is to be read and when, and puts the result where it belongs: into the page
// (Page::inkText), and into its file. The reading itself is done by InkReader on its own
// thread, one job after the other: a page, or the tiles of a canvas that were changed.
//
// By itself, it only looks at what was changed and at what can be seen. readAll() goes
// through a notebook with one page or tile in memory at a time, so its size doesn't matter,
// and notebooks can be closed meanwhile.
// ============================================================================

#include "../core/Document.h"
#include "../ocr/InkReader.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QTimer>

class AppState;
class DocumentManager;
class DocumentViewport;

class Ocr : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY changed)
    Q_PROPERTY(bool automatic READ isAutomatic WRITE setAutomatic NOTIFY changed)
    Q_PROPERTY(QStringList languages READ languages NOTIFY changed)

public:
    Ocr(AppState* app, DocumentManager* notebooks, QObject* parent = nullptr);
    ~Ocr() override;
    /// Makes the engine. What was asked for before is done then.
    void start();
    /// Waits for what is being read to end. Nothing is read after that.
    void quit();

    // ===== The engine =====

    /// Text that was read before is there without one.
    bool isAvailable() const { return m_available; }
    QStringList languages() const { return m_languages; }
    /// It has to be fetched when it is used first.
    bool needsDownload(const QString& language) const
    {
        return !m_downloaded.isEmpty() && !m_downloaded.contains(language);
    }
    /// What a list of languages calls the choice of none, and what there is to say about it
    QString anyLanguageName() const;
    QString anyLanguageHint() const;

    // ===== Reading =====

    Q_INVOKABLE void readPage();  ///< All that can be seen
    Q_INVOKABLE void readAll();
    /// What is being read is finished.
    void stopReading();
    /// Of readAll(). 0 to 1, or -1: nothing is read
    qreal progress() const;

    // ===== The notebook in use =====

    bool isAutomatic() const { return notebook() && notebook()->ocrAutoRecognize; }
    void setAutomatic(bool automatic);
    void setLanguage(Document* notebook, const QString& language);
    /// Someone else has changed how @p notebook wants it.
    void settingsChanged(Document* notebook);
    /// The app's language is another.
    void appSettingsChanged() { showNotebook(); }

    /// What came of it, for the user
    struct Report {
        enum What { Page, All, Failed } what = Page;
        int words = 0;       ///< Of a page
        int read = 0;        ///< Pages, of all
        int withText = 0;
        int failed = 0;
        QString failure;     ///< What the engine says
        QString notebook;    ///< Of all pages: its session. Another one may be in use by now.
    };

signals:
    void changed();
    /// Only of what the user has asked for, not of what is read by itself. Failures always.
    void reported(const Ocr::Report& report);
    void progressChanged();
    /// @p forMs: how long it is worth showing. 0: until there is something else
    void told(const QString& message, int forMs);

private:
    /// Something to read: a page or tiles of one notebook
    struct Work {
        enum Why { Changed, Asked, All } why = Changed;
        QString notebook;                    ///< Its session id
        QString page;                        ///< UUID. Empty for a canvas
        QVector<Document::TileCoord> tiles;
    };
    Document* notebook() const;
    Document* notebookBySession(const QString& id) const;
    template <typename What>
    void inReader(What what)
    {
        if (m_reader) {
            QMetaObject::invokeMethod(m_reader, std::move(what), Qt::QueuedConnection);
        }
    }
    void useLanguageOf(const Document* notebook);
    void showNotebook();
    /// Changed, or seen for the first time, or read by an older version
    void readChanged();
    void readCorrected();
    void add(const Work& work);
    void goOn();
    bool begin(const Work& work);
    bool nextOfAll(Work& work);
    InkReader::Source sourceOf(Document* notebook, Document::TileCoord tile) const;
    void isRead(const InkReader::Result& result);
    void store(Document* notebook, const InkReader::Result& result);
    void rest();

    AppState* m_app;
    DocumentManager* m_notebooks;
    QThread m_thread;
    InkReader* m_reader;      ///< Lives in m_thread and ends with it. Null after quit()
    QTimer m_readSoon;        ///< When the pen has rested for a while
    QTimer m_isPenUp;         ///< While it rests because of the pen
    QPointer<DocumentViewport> m_inUse;

    QList<Work> m_waiting;    ///< Short: of each page or canvas there is one
    Work m_work;              ///< What is being read
    int m_job = 0;            ///< Its number. They grow
    bool m_reading = false;
    Report m_page;            ///< Of what the user has asked for

    bool m_available = false;
    bool m_started = false;   ///< The engine has said whether it is there
    bool m_findsLanguage = true;
    QStringList m_languages;
    QStringList m_downloaded;

    /// Reading a whole notebook
    struct Run {
        bool on = false;
        QString notebook;                    ///< Its session id
        QVector<QString> pages;              ///< UUIDs
        QVector<Document::TileCoord> tiles;
        int next = 0;                        ///< Of those
        Report report;
        int all() const { return int(pages.size() + tiles.size()); }
    } m_run;

    friend class DocumentSessionTests;
    friend class ModelTests;
};
