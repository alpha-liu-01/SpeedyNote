#pragma once

// ============================================================================
// Ocr - Reading the handwriting in a window's notebooks
// ============================================================================
// Says what is to be read and when, and puts the result where it belongs: into the page
// (Page::inkText), and into its file. The reading itself is done by InkReader on its own
// thread, one job after the other: a page, or the tiles of a canvas that were changed.
//
// By itself (one switch for all notebooks), it first reads what was changed and what can be
// seen. When nothing has happened for a while and there is enough power, the rest of the
// notebook in use follows, if nobody has read it yet or only an older version has. What was
// read is remembered on this device (ReadBefore), so opening a notebook again costs nothing.
//
// readAll() goes through a notebook at once. Either way one page or tile is in memory at a
// time, so the size of a notebook doesn't matter, and it can be closed meanwhile.
// ============================================================================

#include "../core/Document.h"
#include "../ocr/InkReader.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <memory>

class AppState;
class DocumentManager;
class DocumentViewport;
class ReadBefore;

class Ocr : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY changed)
    Q_PROPERTY(bool automatic READ isAutomatic WRITE setAutomatic NOTIFY changed)
    /// Pages (of a canvas: tiles) of the notebook in use that will be looked at when there is time. -1: nobody knows yet
    Q_PROPERTY(int left READ left NOTIFY leftChanged)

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
    /// Not known yet counts: what is asked for waits until it is
    bool mayBeAvailable() const { return m_available || !m_started; }

    // ===== Reading =====

    Q_INVOKABLE void readPage();  ///< All that can be seen
    Q_INVOKABLE void readAll();
    /// What is being read is finished.
    void stopReading();
    /// Of readAll(). 0 to 1, or -1: nothing is read
    qreal progress() const;

    // ===== For Thorough =====

    /// Reads a page or some tiles once more, with what was learned, and says what the large model
    /// still has to be asked. @p only: as in InkReader::Job. @return the number that looked() has
    int look(const QString& notebook, const QString& page, const QVector<Document::TileCoord>& tiles, const QSet<QString>& only);
    void learn(const QVector<InkThorough>& said);
    Document* notebookBySession(const QString& id) const;

    // ===== By itself =====

    static bool isAutomatic();
    void setAutomatic(bool automatic);
    /// Whether it is on, or which scripts are read, is different now.
    void settingsChanged();
    int left() const { return m_rest.isKnown ? int(m_rest.names.size()) : -1; }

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
    void leftChanged();
    /// @p failure: not empty if it couldn't be read, or is gone. @p words: that are there now
    void looked(int number, const QVector<InkReader::Wanted>& wanted, int words, const QString& failure);
    /// Something that was changed has been read. Of a canvas @p page is empty
    void changedIsRead(const QString& notebook, const QString& page, const QVector<Document::TileCoord>& tiles);
    /// The file of a further script (ReaderFiles) can't be used.
    void scriptBroken(const QString& id);
    /// @p forMs: how long it is worth showing. 0: until there is something else
    void told(const QString& message, int forMs);

private:
    /// Something to read: a page or tiles of one notebook
    struct Work {
        enum Why { Changed, Asked, All, Rest, Look } why = Changed;
        QString notebook;                    ///< Its session id
        QString page;                        ///< UUID. Empty for a canvas
        QVector<Document::TileCoord> tiles;
        QSet<QString> only;                  ///< Of a look
        int number = 0;                      ///< Of a look
    };
    Document* notebook() const;
    template <typename What>
    void inReader(What what)
    {
        if (m_reader) {
            QMetaObject::invokeMethod(m_reader, std::move(what), Qt::QueuedConnection);
        }
    }
    void showNotebook();
    /// Changed, or seen for the first time, or read by an older version
    void readChanged();
    void readCorrected();
    void add(const Work& work);
    void goOn();
    bool begin(const Work& work);
    bool nextOfAll(Work& work);
    /// Is this a good moment for what nobody waits for?
    bool isQuiet() const;
    void goOnWithRest();
    void findRest();
    bool nextOfRest(Work& work);
    void restIsRead(const Work& work, bool failed);
    void forgetRest();
    InkReader::Source sourceOf(Document* notebook, Document::TileCoord tile) const;
    void isRead(const InkReader::Result& result);
    void store(Document* notebook, const InkReader::Result& result);
    void giveWay();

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
    int m_looks = 0;
    Report m_page;            ///< Of what the user has asked for

    bool m_available = false;
    bool m_started = false;   ///< The engine has said whether it is there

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

    /// What is left of the notebook in use
    struct Rest {
        bool isKnown = false;
        QString notebook;                    ///< Its session id
        QStringList names;                   ///< See ReadBefore. The next one is the last
        std::shared_ptr<ReadBefore> before;  ///< Only used on the reader's thread
        int number = 0;                      ///< Of the search for them
    } m_rest;
    QTimer m_restSoon;
    QElapsedTimer m_used;                    ///< Since something was done in a notebook
    int m_quietMs = 8000;                    ///< So long nothing has happened

    friend class DocumentSessionTests;
    friend class ModelTests;
};
