#pragma once

// ============================================================================
// Ocr - Reading the handwriting in a window's notebooks
// ============================================================================
// What is read and how it is shown is up to the notebook: automatic(),
// textShown(), unsureMarked() and snapped() are those of the one in use.
//
// The engine works on its own thread. A few pages at a time are given to it, so
// the size of a notebook doesn't matter, and notebooks can be closed meanwhile.
// ============================================================================

#include "../core/Document.h"
#include "../ocr/OcrTextBlock.h"
#include "../ocr/OcrWorker.h"

#include <QObject>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <functional>

class AppState;
class DocumentManager;

class Ocr : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY changed)
    Q_PROPERTY(bool scores READ hasScores NOTIFY changed)
    Q_PROPERTY(bool automatic READ isAutomatic WRITE setAutomatic NOTIFY changed)
    Q_PROPERTY(bool textShown READ isTextShown WRITE setTextShown NOTIFY changed)
    Q_PROPERTY(bool unsureMarked READ isUnsureMarked WRITE setUnsureMarked NOTIFY changed)
    Q_PROPERTY(bool snapped READ isSnapped WRITE setSnapped NOTIFY changed)
    Q_PROPERTY(QStringList languages READ languages NOTIFY changed)

public:
    Ocr(AppState* app, DocumentManager* notebooks, QObject* parent = nullptr);
    ~Ocr() override;
    /// Makes the engine. What was asked for before is done then.
    void start();
    /// Waits for the engine to end. Nothing is read after that.
    void quit();

    // ===== The engine =====

    /// Text that was read before can be shown without one.
    bool isAvailable() const { return m_available; }
    /// Whether it knows how sure it is
    bool hasScores() const { return m_scores; }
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
    /// The pages the engine has already are still read.
    void stopReading();
    /// Of readAll(). 0 to 1, or -1: nothing is read
    qreal progress() const;

    // ===== The notebook in use =====

    bool isAutomatic() const { return notebook() && notebook()->ocrAutoRecognize; }
    void setAutomatic(bool automatic);
    bool isTextShown() const { return notebook() && notebook()->ocrTextVisible(); }
    void setTextShown(bool shown) { setTextShown(shown, QString()); }
    /// @p session: of another notebook than the one in use
    void setTextShown(bool shown, const QString& session);
    bool isUnsureMarked() const { return m_scores && notebook() && notebook()->ocrShowConfidence(); }
    void setUnsureMarked(bool marked);
    bool isSnapped() const { return notebook() && notebook()->ocrSnapToBackground; }
    void setSnapped(bool snapped);

    /// Recognized text stays as it is, whatever is read there again.
    Q_INVOKABLE void lockAll();
    /// The same for the one that is selected, and back
    void toggleLock();
    void setLanguage(Document* notebook, const QString& language);
    /// Someone else has changed how @p notebook wants it.
    void settingsChanged(Document* notebook);
    /// Those of the app are different.
    void appSettingsChanged() { showNotebook(); }
    /// What the view darkens is another now (Document::setDarkMode).
    void lookChanged();

    /// What came of it, for the user
    struct Report {
        enum What { Page, All, Failed } what = Page;
        int words = 0;       ///< Of a page
        int read = 0;        ///< Pages, of all
        int withText = 0;
        int failed = 0;
        bool hidden = false; ///< There is text, but it isn't shown.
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
    Document* notebook() const;
    Document* notebookBySession(const QString& id) const;
    template <typename Work>
    void inWorker(Work work)
    {
        QMetaObject::invokeMethod(m_worker, std::move(work), Qt::QueuedConnection);
    }
    void useLanguageOf(const Document* notebook);
    void showNotebook();
    void showOnLoadedPages();
    void readChanged();
    void readNextPages();
    void askedIsDone(const QString& id);
    void pageRead(const QString& id, const QVector<OcrTextBlock>& blocks);
    void setBlocks(Document* notebook, Page* page, const QVector<OcrTextBlock>& blocks);

    AppState* m_app;
    DocumentManager* m_notebooks;
    QThread m_thread;
    OcrWorker* m_worker;  ///< Lives in m_thread and ends with it
    QTimer m_readSoon;    ///< When the pen has rested for a while
    QSet<QString> m_asked;  ///< Pages that readPage() has given to the engine
    Report m_page;          ///< Of those

    bool m_available = false;
    bool m_scores = false;
    bool m_findsLanguage = true;
    QStringList m_languages;
    QStringList m_downloaded;

    /// Reading a whole notebook
    struct Run {
        QString notebook;                    ///< Its session id
        QVector<QString> pages;              ///< UUIDs
        int next = 0;                        ///< Of those
        QVector<Document::TileCoord> tiles;  ///< Still to be read
        int all = 0;                         ///< How many there were to read
        int read = 0;
        int withText = 0;
        int failed = 0;
        QString failure;                     ///< The last one
        bool waiting = false;                ///< For the engine
        bool waitingForOther = false;        ///< With pages of the run before this one
    } m_run;

    friend class DocumentSessionTests;
    friend class ModelTests;
};
